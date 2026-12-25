// themisto: the kernel supervisor.
//
// Spawns and supervises `elara` kernel processes, speaking ZMQ to
// each (reusing the existing client transport code, see session_registry.*)
// and re-exposing sessions over REST (http_api.*) + WebSocket (ws_relay.*)
// so that a Node/Electron consumer (lib/session/supervisor-client.ts) never
// needs a native ZMQ binding in-process.
//
// On startup this prints one JSON line to stdout announcing the bound HTTP
// and WS ports, then blocks until killed by its parent -- the same "wait
// for a ready line, then own the child's lifecycle" shape session-manager.ts
// already used for the old IPC-based worker (see the workerReady message it
// used to wait for), just via stdout instead of Node IPC since this process
// isn't a Node child anymore.
#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <future>
#include <iostream>
#include <csignal>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "adrastea/json.hpp"

#include "access.hpp"
#include "activity.hpp"
#include "auth.hpp"
#include "http_api.hpp"
#include "jupyterhub.hpp"
#include "kernel_process.hpp"
#include "kernelspecs.hpp"
#include "python_packages.hpp"
#include "session_registry.hpp"
#include "ws_relay.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace
{
    std::unordered_map<std::string, std::string> parseArgs(int argc, char* argv[])
    {
        // "--name value", "--name=value", or "--name" alone (a switch, value "").
        std::unordered_map<std::string, std::string> args;
        for (int i = 1; i < argc; ++i)
        {
            std::string flag = argv[i];
            if (flag.rfind("--", 0) != 0) continue;
            if (std::size_t equals = flag.find('='); equals != std::string::npos)
            {
                args[flag.substr(2, equals - 2)] = flag.substr(equals + 1);
                continue;
            }
            bool hasValue = i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0;
            args[flag.substr(2)] = hasValue ? argv[++i] : "";
        }
        return args;
    }

    // A switch or an option misspelled must not go unnoticed: a limit would not be there, say.
    void checkNames(int argc, char* argv[])
    {
        static const std::set<std::string> known = {
            "allow-origin", "apps", "base-url", "end-with-stdin", "find", "hash-password", "history-days", "history-dir", "home", "host", "idle-shutdown-minutes",
            "insecure-http", "install", "jupyter", "jupyterhub", "kernel-exe", "max-client-buffer-mb", "max-memory-mb", "max-running-seconds",
            "max-sessions", "min-version", "no-auth", "no-busy-helper", "notebook", "port", "python-kernel-exe", "registration-ip", "replay-buffer-mb",
            "root-dir", "stata-kernel-exe", "warm-kernels"
        };
        bool afterOption = false;
        for (int i = 1; i < argc; ++i)
        {
            const std::string arg = argv[i];
            const bool option = arg.starts_with("--");
            const std::string name = option ? arg.substr(2, arg.find('=') - 2) : "";
            if (option ? !known.count(name) : !afterOption) throw std::invalid_argument("there is no option " + arg);
            afterOption = option && arg.find('=') == std::string::npos;
        }
    }

    // The number given with an option, or `otherwise` when it is not given.
    long long numberOf(const std::unordered_map<std::string, std::string>& args, const std::string& name, long long otherwise, long long least, long long most)
    {
        const auto given = args.find(name);
        if (given == args.end()) return otherwise;
        const std::string& text = given->second;
        long long value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (error != std::errc() || end != text.data() + text.size() || value < least || value > most)
        {
            throw std::invalid_argument("--" + name + " takes a number from " + std::to_string(least) + " to " + std::to_string(most) + ", not '" + text + "'");
        }
        return value;
    }

    constexpr long long kMostMegabytes = 1 << 24; // 16 TB

    long currentProcessId()
    {
#ifdef _WIN32
        return static_cast<long>(GetCurrentProcessId());
#else
        return static_cast<long>(getpid());
#endif
    }

    // This program's own file. Not what it was called by: found on the PATH (as in a container), that is only its name.
    std::filesystem::path ownPath(const char* argv0)
    {
#ifdef _WIN32
        std::vector<wchar_t> name(32768);
        const DWORD length = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
        if (length > 0 && length < name.size()) return std::wstring(name.data(), length);
#elif defined(__APPLE__)
        std::vector<char> name(4096);
        auto size = static_cast<std::uint32_t>(name.size());
        std::error_code ec;
        if (_NSGetExecutablePath(name.data(), &size) == 0)
        {
            const auto real = std::filesystem::canonical(name.data(), ec);
            if (!ec) return real;
        }
#else
        std::error_code ec;
        const auto real = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec) return real;
#endif
        return std::filesystem::absolute(argv0);
    }

    std::string siblingExePath(const char* argv0, const char* name)
    {
        const std::filesystem::path selfDir = ownPath(argv0).parent_path();
#ifdef _WIN32
        return (selfDir / (std::string(name) + ".exe")).string();
#else
        return (selfDir / name).string();
#endif
    }
}

namespace
{
    bool isLoopback(const std::string& host)
    {
        return host == "localhost" || host == "::1" || host.starts_with("127.");
    }

    std::vector<std::string> splitList(const std::string& text)
    {
        std::vector<std::string> parts;
        std::stringstream stream(text);
        for (std::string part; std::getline(stream, part, ',');)
        {
            if (!part.empty()) parts.push_back(part);
        }
        return parts;
    }

    // What the command line and the environment say about who may connect, from
    // where. Throws, saying what is wrong, rather than start a supervisor more
    // open than was meant: whoever gets in can run any code as this user.
    themisto::ServerOptions serverOptions(std::unordered_map<std::string, std::string>& args, const std::string& token, const std::filesystem::path& ownFolder)
    {
        themisto::ServerOptions options;
        // --notebook [folder]: the notebook page, which speaks to this server as Jupyter's own pages do to theirs
        if (args.count("notebook"))
        {
            // (a login is for the apps alone then: it may not run code)
            if (args.count("apps")) throw std::invalid_argument("--notebook can't be used with --apps: start two");
            const std::filesystem::path page = args["notebook"].empty() ? ownFolder / "notebook" : std::filesystem::path(args["notebook"]);
            if (!std::filesystem::is_regular_file(page / "index.html")) throw std::invalid_argument("--notebook: the page is not in " + page.string());
            options.notebookPage = page.string();
            args["jupyter"];
        }
        if (args.count("host")) options.host = args["host"];
        options.port = static_cast<int>(numberOf(args, "port", options.port, 0, 65535));
        if (args.count("base-url")) options.base = args["base-url"];
        std::vector<std::string> origins = args.count("allow-origin") ? splitList(args["allow-origin"]) : std::vector<std::string>();
        options.maxQueuedBytes = static_cast<std::size_t>(numberOf(args, "max-client-buffer-mb", static_cast<long long>(options.maxQueuedBytes >> 20), 0, kMostMegabytes)) << 20;

        const bool noAuth = args.count("no-auth") > 0;
        const char* passwordHash = std::getenv("THEMISTO_PASSWORD_HASH");
        if (args.count("jupyterhub"))
        {
            if (noAuth) throw std::invalid_argument("--no-auth can't be used with --jupyterhub");
            options.hub = std::make_shared<themisto::JupyterHub>(themisto::JupyterHub::settingsFromEnvironment());
            options.hub->askVersion();
            const auto& hub = options.hub->settings();
            options.authenticators.push_back(options.hub);
            options.base = themisto::percentDecode(hub.servicePrefix);
            options.publicBase = hub.servicePrefix; // (as the hub has escaped it)
            origins.push_back("self");
            // where the hub's proxy will look for this server: "http://<ip>:<port>/..."
            if (hub.serviceUrl.starts_with("http://"))
            {
                const std::string address = hub.serviceUrl.substr(7, hub.serviceUrl.find('/', 7) - 7);
                const std::size_t colon = address.rfind(':');
                if (!args.count("host")) options.host = address.substr(0, colon).empty() ? "0.0.0.0" : address.substr(0, colon);
                if (!args.count("port") && colon != std::string::npos) options.port = std::stoi(address.substr(colon + 1));
            }
        }
        else if (!noAuth)
        {
            options.authenticators.push_back(std::make_shared<themisto::TokenAuthenticator>(token));
            if (passwordHash && *passwordHash)
            {
                options.authenticators.push_back(std::make_shared<themisto::PasswordAuthenticator>(passwordHash));
                origins.push_back("self"); // a password is for the login page
            }
        }
        if (args.count("apps")) origins.push_back("self"); // the apps' own pages
        // Jupyter's clients in Python send the address they connect to as their Origin. (They need the token as ever.)
        if (args.count("jupyter") || args.count("root-dir")) origins.push_back("self");
        options.origins = themisto::OriginPolicy(std::move(origins));

        if (!options.base.starts_with('/')) options.base = "/" + options.base;
        if (!options.base.ends_with('/')) options.base += '/';

        if (args.count("jupyter") || args.count("root-dir") || options.hub)
        {
            options.jupyterRoot = args.count("root-dir") ? args["root-dir"] : std::filesystem::current_path().string();
            if (!std::filesystem::is_directory(*options.jupyterRoot)) throw std::invalid_argument("--root-dir is not a folder: " + *options.jupyterRoot);
        }
        for (const char* name : { "host", "port", "base-url" }) options.webSockets = options.webSockets || args.count(name);
        options.webSockets = options.webSockets || options.jupyterRoot || options.origins.any();

        if (noAuth && (!isLoopback(options.host) || options.origins.any() || options.jupyterRoot))
        {
            throw std::invalid_argument("--no-auth is for tests on this machine only: not with --host, --allow-origin, --apps or --jupyter");
        }
        if (!isLoopback(options.host) && !options.hub)
        {
            if (!args.count("insecure-http"))
            {
                throw std::invalid_argument("--host " + options.host + " would send the token, and everything else, unencrypted over the network. "
                    "Put a proxy that does HTTPS in front of Themisto on 127.0.0.1 instead, or, when the network itself is private "
                    "(a container's, a VPN), say so with --insecure-http");
            }
            if (token.size() < 16) throw std::invalid_argument("JOVIAN_SUPERVISOR_TOKEN is too short to be reached from the network: use 16 characters or more");
        }
        return options;
    }
}

#ifdef __linux__
namespace
{
    // The first process of a container is also the parent of every process whose own parent ends -- what a kernel's
    // code left running -- and has to take note when they end, or they stay, as "defunct", until no process can be
    // started any more. So there it does only that, and Themisto is a process of its own under it, which it passes
    // the signals on to and ends with. (What `docker run --init` adds; most containers are started without.)
    // Returns in Themisto only.
    void beContainerInit()
    {
        if (getpid() != 1) return;
        sigset_t all, before;
        sigfillset(&all);
        sigprocmask(SIG_SETMASK, &all, &before);
        const pid_t themisto = fork();
        if (themisto <= 0) // (or there can't be two: on as the only one)
        {
            sigprocmask(SIG_SETMASK, &before, nullptr);
            return;
        }
        for (;;)
        {
            int number = 0;
            if (sigwait(&all, &number) != 0) continue;
            if (number != SIGCHLD)
            {
                kill(themisto, number);
                continue;
            }
            int status = 0;
            for (pid_t ended; (ended = waitpid(-1, &status, WNOHANG)) > 0;)
            {
                if (ended == themisto) _exit(WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
            }
        }
    }
}
#endif

#ifndef _WIN32
namespace
{
    int stopPipe[2] = { -1, -1 };

    // Being asked to stop (JupyterHub's way, systemd's, docker's, Ctrl+C) stops the sessions first, as POST /shutdown does.
    void stopOnSignals(const std::function<void()>& stop)
    {
        if (pipe(stopPipe) != 0) return;
        for (const int end : stopPipe) fcntl(end, F_SETFD, FD_CLOEXEC);
        struct sigaction action{};
        action.sa_handler = [](int) {
            const int before = errno;
            const ssize_t ignored = write(stopPipe[1], "x", 1); // (little else may be done here)
            (void)ignored;
            errno = before;
        };
        action.sa_flags = SA_RESTART;
        for (const int number : { SIGINT, SIGTERM, SIGHUP })
        {
            struct sigaction before{};
            // (one that is ignored, by nohup, stays so)
            if (sigaction(number, nullptr, &before) == 0 && before.sa_handler != SIG_IGN) sigaction(number, &action, nullptr);
        }
        std::thread([stop] {
            char asked;
            while (read(stopPipe[0], &asked, 1) < 0 && errno == EINTR) {}
            stop();
        }).detach();
    }
}
#endif

namespace
{
    int run(int argc, char* argv[]);
}

int main(int argc, char* argv[])
{
#ifdef __linux__
    beContainerInit();
#endif
    try
    {
        return run(argc, argv);
    }
    catch (const std::exception& e)
    {
        std::cerr << "[themisto] FATAL: " << e.what() << std::endl;
        std::_Exit(1); // (threads may have been started)
    }
}

namespace
{
int run(int argc, char* argv[])
{
#ifndef _WIN32
    // A supervisor that outlives the client that started it (persistent
    // mode) keeps writing kernel output to a pipe nobody reads any more:
    // that must fail quietly, not kill the process.
    std::signal(SIGPIPE, SIG_IGN);
#endif
    checkNames(argc, argv);
    auto args = parseArgs(argc, argv);

    // Prints what THEMISTO_PASSWORD_HASH takes, for the password on stdin (not
    // an argument, which other users of the machine can read).
    if (args.count("hash-password"))
    {
        std::string password;
        std::getline(std::cin, password);
        if (!password.empty() && password.back() == '\r') password.pop_back();
        if (password.empty())
        {
            std::cerr << "[themisto] FATAL: no password on stdin" << std::endl;
            return 1;
        }
        std::cout << themisto::hashPassword(password) << std::endl;
        return 0;
    }

    // --find r|python|stata|ark|jupyter [--home=PATH] [--min-version=X]: prints
    // what is installed as one line of JSON, without starting a supervisor
    // (lib/session/runtimes.ts asks this way). GET /runtimes/<what> answers the same.
    if (args.count("find"))
    {
        const auto found = themisto::findInstalled(args["find"], args["home"], args["min-version"]);
        if (!found)
        {
            std::cerr << "[themisto] FATAL: --find takes r, python, stata, ark or jupyter" << std::endl;
            return 1;
        }
        std::cout << found->dump(-1, ' ', false, adrastea::json::error_handler_t::replace) << std::endl;
        return 0;
    }

    // --install python|python-environment: does what the request on stdin says (as POST /installs/<what> takes it, and
    // answered the same way, a JSON object on each line), without a supervisor, and so without looking at sessions.
    if (args.count("install"))
    {
        auto send = [](adrastea::json event, const char* type) {
            event["type"] = type;
            std::cout << event.dump(-1, ' ', false, adrastea::json::error_handler_t::replace) << std::endl;
        };
        themisto::InstallReport report;
        report.output = [&](const std::string& line) { send({ { "line", line } }, "output"); };
        try
        {
            const auto request = adrastea::json::parse(std::cin);
            if (args["install"] == "python") send(themisto::ensurePythonPackages(nullptr, request, report), "result");
            else if (args["install"] == "python-environment")
            {
                themisto::ensurePythonEnvironment(nullptr, request, report);
                send(adrastea::json::object(), "result");
            }
            else throw std::invalid_argument("--install takes python or python-environment");
            return 0;
        }
        catch (const themisto::CallError& e)
        {
            send({ { "name", e.name }, { "message", e.what() } }, "error");
        }
        catch (const std::exception& e)
        {
            send({ { "name", "Error" }, { "message", e.what() } }, "error");
        }
        return 1;
    }

    std::string kernelExePath = args.count("kernel-exe") ? args["kernel-exe"] : siblingExePath(argv[0], "elara");
    std::string pythonKernelExePath = args.count("python-kernel-exe") ? args["python-kernel-exe"]
                                                                       : siblingExePath(argv[0], "carpo");
    std::string stataKernelExePath = args.count("stata-kernel-exe") ? args["stata-kernel-exe"]
                                                                     : siblingExePath(argv[0], "callisto");
    std::string registrationIp = args.count("registration-ip") ? args["registration-ip"] : "127.0.0.1";

    // None of Jovian's own kernels has to be there: a session of a missing one
    // fails with a clear error (SessionRegistry::createSessionWithId()), and
    // everything else -- the others, Ark, any installed Jupyter kernel -- works.
    std::map<std::string, std::string> kernelExePaths;
    for (const auto& [type, language, path] : { std::tuple{ "r", "R", kernelExePath },
                                                std::tuple{ "python", "Python", pythonKernelExePath },
                                                std::tuple{ "stata", "Stata", stataKernelExePath } })
    {
        if (std::filesystem::exists(path))
        {
            kernelExePaths[type] = path;
        }
        else
        {
            std::cerr << "[themisto] NOTE: no " << language << " kernel executable found at " << path
                      << " -- sessions with kernelType '" << type << "' will fail to create." << std::endl;
        }
    }

    themisto::SessionRegistry registry(kernelExePaths, registrationIp,
        // --replay-buffer-mb N: how much output is kept for a session nobody is attached to
        static_cast<std::size_t>(numberOf(args, "replay-buffer-mb", themisto::SessionHub::kDefaultReplayBytes >> 20, 0, kMostMegabytes)) << 20);
#ifndef _WIN32
    themisto::raiseFileLimit();
#endif
    // --no-busy-helper: completion and inspection wait for a busy R session's cell, with no helper R process to answer
    registry.useBusyHelpers(!args.count("no-busy-helper"));
    // --max-memory-mb N, --max-running-seconds N: what each session's kernel may use, and each of its executions take;
    // --max-sessions N: how many sessions a user may have
    registry.setLimits({ numberOf(args, "max-memory-mb", 0, 1, kMostMegabytes), numberOf(args, "max-running-seconds", 0, 1, 1'000'000'000) },
                       static_cast<std::size_t>(numberOf(args, "max-sessions", 0, 1, 1'000'000)));
    // --history-dir DIR: what sessions ran is kept there too, for --history-days N after the last of it (30)
    if (args.count("history-dir"))
    {
        try
        {
            if (args["history-dir"].empty()) throw std::invalid_argument("--history-dir needs a folder");
            const long long days = numberOf(args, "history-days", 30, 0, 36'500);
            registry.keepHistoryIn(std::make_shared<themisto::HistoryStore>(std::filesystem::path(args["history-dir"]), std::chrono::hours(24 * days)));
        }
        catch (const std::exception& e)
        {
            std::cerr << "[themisto] FATAL: the history can't be kept: " << e.what() << std::endl;
            return 1;
        }
    }
    registry.startRegistrationListener();
    // --warm-kernels N: that many kernels wait, started, for sessions to come
    if (const long long count = numberOf(args, "warm-kernels", 0, 0, 32); count > 0) registry.keepWarm(static_cast<std::size_t>(count));

    // The token every client request must carry (access.hpp). The parent
    // may choose it (JOVIAN_SUPERVISOR_TOKEN: in the environment, which other
    // users cannot read, unlike the command line) -- a client reconnecting to
    // a supervisor it started earlier needs to know it in advance -- else a
    // new random one. --no-auth turns the check off (tests only).
    std::string token;
    if (!args.count("no-auth"))
    {
        const char* fromEnv = std::getenv("JOVIAN_SUPERVISOR_TOKEN");
        token = fromEnv && *fromEnv ? std::string(fromEnv) : themisto::access::newToken();
    }

    // --idle-shutdown-minutes N: exit (stopping every session) once no client
    // has been connected, or made a request, for N minutes and no kernel is
    // at work. For a supervisor
    // left running so a client can reconnect (a persistent SessionManager).
    const long long idleShutdownMinutes = numberOf(args, "idle-shutdown-minutes", 0, 0, 10'000'000);

    themisto::Activity activity;

    themisto::ServerOptions options;
    try
    {
        options = serverOptions(args, token, ownPath(argv[0]).parent_path());
        // --apps PATH: a folder of Shiny apps, or a file that says which there are, to serve to visitors
        if (args.count("apps")) options.apps = std::make_shared<themisto::AppHost>(registry, args["apps"]);
    }
    catch (const std::exception& e)
    {
        std::cerr << "[themisto] FATAL: " << e.what() << std::endl;
        return 1;
    }
    const auto apps = options.apps;
    const auto hub = options.hub;
    const bool oneServer = options.webSockets;
    const std::string host = options.host;
    const std::string base = options.base;
    const std::size_t maxQueuedBytes = options.maxQueuedBytes;

    themisto::HttpApi httpApi(registry, activity, std::move(options));
    std::mutex shutdownMutex;
    std::condition_variable shutdownCv;
    bool shutdownRequested = false;
    const auto requestShutdown = [&]() {
        {
            std::lock_guard<std::mutex> lock(shutdownMutex);
            shutdownRequested = true;
        }
        shutdownCv.notify_all();
    };
    httpApi.onShutdownRequested(requestShutdown);
#ifndef _WIN32
    stopOnSignals(requestShutdown);
#endif
    // --end-with-stdin: the program that started this one holds the other end of its standard input, and the system
    // closes that when the program ends, however it does
    if (args.count("end-with-stdin"))
    {
        std::thread([requestShutdown] {
            while (std::cin.get() != std::char_traits<char>::eof()) {}
            std::cerr << "[themisto] the program that started this one is gone; shutting down" << std::endl;
            requestShutdown();
        }).detach();
    }
    int httpPort = 0;
    try
    {
        httpPort = httpApi.start();
    }
    catch (const std::exception& e)
    {
        std::cerr << "[themisto] FATAL: " << e.what() << std::endl;
        return 1;
    }

    if (apps) apps->start();

    // Opened to other clients, everything is on the one HTTP port, behind the
    // same checks; the relay on a port of its own is the locked-down local
    // supervisor's.
    themisto::WsRelay wsRelay(registry, token, activity, maxQueuedBytes);
    const int wsPort = oneServer ? httpPort : wsRelay.start();

    adrastea::json ready = {
        { "type", "supervisorReady" },
        { "httpPort", httpPort },
        { "wsPort", wsPort },
        // with JupyterHub, only the hub's tokens count
        { "token", hub ? "" : token },
        { "pid", currentProcessId() }
    };
    if (oneServer) ready["url"] = "http://" + host + ":" + std::to_string(httpPort) + themisto::escapePath(base);
    std::cout << ready.dump() << std::endl;
    std::cout.flush();

    // Runs until a client asks it to stop (POST /shutdown), it has been idle
    // for --idle-shutdown-minutes, or its parent kills it (the usual end:
    // lib/session/supervisor-client.ts owns this process).
    {
        std::unique_lock<std::mutex> lock(shutdownMutex);
        auto nextReport = std::chrono::steady_clock::now();
        const std::chrono::seconds reportInterval = hub ? hub->settings().activityInterval : std::chrono::seconds(300);
        for (;;)
        {
            shutdownCv.wait_for(lock, std::min<std::chrono::seconds>(reportInterval, std::chrono::seconds(5)), [&] { return shutdownRequested; });
            if (shutdownRequested) break;
            if (hub && std::chrono::steady_clock::now() >= nextReport)
            {
                // Every five minutes unless told otherwise, as jupyterhub-singleuser does. On a thread of its own: the hub may be slow to
                // answer. A kernel at work counts as activity, or a long cell would be stopped under its user.
                nextReport = std::chrono::steady_clock::now() + reportInterval;
                const auto now = std::chrono::system_clock::now();
                const auto lastActivity = registry.anyBusy() ? now : now - std::chrono::milliseconds(activity.idleMs());
                std::thread([hub, lastActivity]() {
                    hub->reportActivity(lastActivity);
                }).detach();
            }
            if (idleShutdownMinutes > 0 && activity.openConnections() <= 0 &&
                activity.idleMs() >= idleShutdownMinutes * 60 * 1000 && !registry.anyBusy())
            {
                std::cerr << "[themisto] idle for " << idleShutdownMinutes << " minutes with no client; shutting down" << std::endl;
                break;
            }
        }
    }

    // Each kernel gets a real shutdown_request, as stopSession() always does.
    const bool anyoneToTell = !registry.sessions().empty() && activity.openConnections() > 0;
    registry.stopAll();
    if (registry.historyStore()) registry.historyStore()->flush();
    // Not httpApi.stop(), which would wait for every open WebSocket: stopping the sessions has told their clients
    // (a moment for that to go out), and nothing else is left to finish. A connection whose session was stopped before
    // is only on its way out, which can take a while: nobody waits for that.
    for (int i = 0; anyoneToTell && i < 40 && activity.openConnections() > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::cout.flush();
    std::cerr.flush();
    std::_Exit(0);
}
}
