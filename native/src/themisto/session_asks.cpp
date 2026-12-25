#include "session_asks.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "adrastea/guid.hpp"
#include "adrastea/middleware.hpp"

namespace themisto
{
    using namespace std::chrono_literals;

    namespace
    {
#ifdef _WIN32
        using Socket = SOCKET;
        constexpr Socket kNoSocket = INVALID_SOCKET;
        void closeSocket(Socket s) { closesocket(s); }
#else
        using Socket = int;
        constexpr Socket kNoSocket = -1;
        void closeSocket(Socket s) { ::close(s); }
#endif

        // Whether something accepts connections there, asked for a quarter of a second.
        bool listens(const std::string& host, int port)
        {
            addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* addresses = nullptr;
            if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0) return false;
            bool connected = false;
            for (const addrinfo* address = addresses; address && !connected; address = address->ai_next)
            {
                const Socket s = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
                if (s == kNoSocket) continue;
#ifdef _WIN32
                u_long on = 1;
                ioctlsocket(s, FIONBIO, &on);
                // Windows tries a refused connection again for two seconds before it says so. Not here (nor in Node).
                TCP_INITIAL_RTO_PARAMETERS once{ TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS, TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS };
                DWORD bytes = 0;
                WSAIoctl(s, SIO_TCP_INITIAL_RTO, &once, sizeof(once), nullptr, 0, &bytes, nullptr, nullptr);
#else
                fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
                if (s >= FD_SETSIZE)
                {
                    closeSocket(s);
                    continue;
                }
#endif
                if (::connect(s, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0) connected = true;
                else
                {
                    fd_set writable;
                    FD_ZERO(&writable);
                    FD_SET(s, &writable);
                    // (Windows tells of a refused connection only here)
                    fd_set refused = writable;
                    timeval wait{ 0, 250'000 };
                    if (::select(static_cast<int>(s) + 1, nullptr, &writable, &refused, &wait) > 0 && FD_ISSET(s, &writable))
                    {
                        int error = 1;
                        socklen_t size = sizeof(error);
                        getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
                        connected = error == 0;
                    }
                }
                closeSocket(s);
            }
            freeaddrinfo(addresses);
            return connected;
        }

        std::string rString(const std::string& text)
        {
            std::string quoted = "'";
            for (const char c : text)
            {
                if (c == '\\' || c == '\'') quoted += '\\';
                quoted += c;
            }
            return quoted + "'";
        }

        std::string shinyCode(const json& args, const std::string& host, int port)
        {
            std::string appDir = args.value("appDir", "");
            std::replace(appDir.begin(), appDir.end(), '\\', '/');
            std::string env;
            if (args.contains("env") && args["env"].is_object())
            {
                for (const auto& [name, value] : args["env"].items())
                {
                    if (value.is_string()) env += (env.empty() ? "" : ", ") + rString(name) + " = " + rString(value.get<std::string>());
                }
            }
            return (env.empty() ? "" : "Sys.setenv(" + env + "); ") + "shiny::runApp(" + rString(appDir) + ", port = " + std::to_string(port) +
                   ", host = " + rString(host) + ", launch.browser = " + (args.value("launchBrowser", false) ? "TRUE" : "FALSE") + ")";
        }

        // Whether an app ended because its port was taken: httpuv's error, or R's for a socket.
        bool portWasTaken(std::string said)
        {
            std::transform(said.begin(), said.end(), said.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return said.contains("failed to create server") || said.contains("address already in use") || said.contains("eaddrinuse");
        }

        // An app on its way: what has come of it, for the thread that waits for it to listen and the one it runs on.
        struct App
        {
            std::mutex mutex;
            std::condition_variable changed;
            bool ended = false;
            bool given = false; // to the client, who is then told of its end
            json end;           // the "executed" frame
            std::string said;   // its last output
        };

        json howItEnded(const std::string& id, const json& reply)
        {
            const std::string status = reply.value("status", "error");
            json frame = { { "type", "executed" }, { "id", id }, { "status", status } };
            if (reply.contains("execution_count")) frame["executionCount"] = reply["execution_count"];
            if (status != "ok") frame["error"] = reply.value("evalue", "Execution error");
            return frame;
        }

        // runApp() blocks R for as long as the app runs: so its turn among the cells lasts as long, on a thread of its own.
        std::shared_ptr<App> launch(SessionRegistry& registry, const Ask& ask, const std::string& code, std::shared_ptr<CellQueue::Turn> turn)
        {
            auto app = std::make_shared<App>();
            registry.inBackground([&registry, sessionId = ask.sessionId, id = ask.id, client = ask.client, code, app, turn]() mutable {
                KernelWait wait;
                wait.timeout = 0ms;
                wait.id = id;
                wait.unlimited = true;
                wait.onText = [&](const std::string& text) {
                    std::lock_guard<std::mutex> lock(app->mutex);
                    app->said += text;
                    if (app->said.size() > 20'000) app->said.erase(0, app->said.size() - 10'000);
                };
                json end;
                try
                {
                    end = howItEnded(id, executeAndWait(registry, sessionId, code, json::object(), wait));
                }
                catch (const std::exception& e)
                {
                    end = { { "type", "executed" }, { "id", id }, { "status", "failed" }, { "error", e.what() } };
                }
                bool given = false;
                {
                    std::lock_guard<std::mutex> lock(app->mutex);
                    app->ended = true;
                    app->end = end;
                    given = app->given;
                }
                app->changed.notify_all();
                turn.reset();
                if (!given) return;
                if (auto session = registry.getSession(sessionId)) session->hub->tell(client, end);
            });
            return app;
        }

        std::string startShiny(SessionRegistry& registry, const Ask& ask, std::shared_ptr<CellQueue::Turn> turn)
        {
            const std::string host = ask.args.value("host", "127.0.0.1");
            const auto readyTimeout = std::chrono::milliseconds(ask.args.value("readyTimeout", 10'000LL));
            const int chosen = ask.args.value("port", 0);
            // Shiny has to be told its port, and binds it only once R gets to runApp(): another process can take one
            // found free here in between. Then, if it was found here, another is tried.
            for (int attempt = 1;; ++attempt)
            {
                const int port = chosen != 0 ? chosen : std::stoi(adrastea::findFreePort());
                const auto app = launch(registry, ask, shinyCode(ask.args, host, port), turn);
                const std::string where = host + ":" + std::to_string(port);
                const auto deadline = std::chrono::steady_clock::now() + readyTimeout;
                for (;;)
                {
                    const bool up = listens(host, port);
                    std::unique_lock<std::mutex> lock(app->mutex);
                    if (app->ended) break;
                    if (up)
                    {
                        app->given = true;
                        return json{ { "host", host }, { "port", port }, { "url", "http://" + where } }.dump();
                    }
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        throw CallError(504, "Timed out waiting for " + where + " to accept connections", "Timeout");
                    }
                    if (registry.stopping()) throw CallError(503, "The supervisor is stopping", kCancelled);
                    app->changed.wait_for(lock, 20ms, [&] { return app->ended; });
                    if (app->ended) break;
                }
                const std::string why = app->end.value("error", "");
                if (chosen == 0 && attempt < 3 && portWasTaken(why + "\n" + app->said)) continue;
                throw CallError(422, "Shiny app exited before it started listening (status: " + app->end.value("status", "") + ")" + (why.empty() ? "" : ": " + why));
            }
        }

        std::string kernelOf(const Session& session) { return session.options.kernelType; }
    }

    std::function<std::string()> prepare(SessionRegistry& registry, Ask ask)
    {
        auto session = registry.getSession(ask.sessionId);
        if (!session || !session->queue) throw CallError(404, "session not found");
        if (!ask.args.is_object()) ask.args = json::object();

        if (ask.what == "history")
        {
            return [history = session->history] { return history->toJson(); };
        }
        if (ask.what == "loaded-packages")
        {
            // what is running or about to may load anything
            if (session->queue->busy()) return [] { return std::string(R"({"packages":null})"); };
            return [&registry, ask] { return json{ { "packages", loadedPackages(registry, ask.sessionId, ask.cancelled) } }.dump(); };
        }

        const std::string kernel = kernelOf(*session);
        if (ask.what == "shiny" && kernel != "r" && kernel != "ark") throw CallError(409, "A Shiny app needs an R session");
        if (ask.what == "shiny" && ask.args.value("appDir", "").empty()) throw CallError(400, "appDir is missing");
        if (ask.what == "r" && !(ask.args.contains("method") && ask.args["method"].is_string())) throw CallError(400, "method is missing");
        if (ask.what != "variables" && ask.what != "table" && ask.what != "r" && ask.what != "shiny")
        {
            throw CallError(400, "a session can't be asked for '" + ask.what + "'");
        }
        if (ask.what == "shiny" && ask.id.empty()) ask.id = adrastea::newGuid().toString();

        std::string error;
        // (the queue is kept for as long as the turn is)
        auto reserved = session->queue->reserve(error, ask.what == "variables" || ask.what == "table");
        if (!reserved) throw CallError(409, error);
        std::shared_ptr<CellQueue::Turn> turn(reserved.release(), [queue = session->queue](CellQueue::Turn* t) { delete t; });
        session.reset();

        return [&registry, ask, kernel, turn = std::move(turn)]() mutable {
            if (const std::string why = turn->wait([&] { return registry.stopping() || (ask.cancelled && ask.cancelled()); }); !why.empty()) throw CallError(409, why);
            if (ask.what == "shiny") return startShiny(registry, ask, std::move(turn));

            KernelWait wait;
            wait.timeout = std::chrono::milliseconds(ask.timeoutMs.value_or(ask.what == "variables" ? 60'000 : 120'000));
            wait.cancelled = ask.cancelled;
            const auto held = std::move(turn); // given back when it is answered
            if (ask.what == "variables") return listVariables(registry, ask.sessionId, wait);
            if (ask.what == "r") return callR(registry, ask.sessionId, ask.args["method"].get<std::string>(), ask.args.value("args", json::object()), wait);
            json request = kernel == "stata" ? json::object() : json{ { "name", "" }, { "start", 1 }, { "count", 100 } };
            request.update(ask.args);
            return readTable(registry, ask.sessionId, request, wait);
        };
    }
}
