#include "app_proxy.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

#include <ixwebsocket/IXWebSocket.h>

#include "auth.hpp"
#include "http_server.hpp"
#include "kernel_calls.hpp"

namespace themisto
{
    // A WebSocket's Close frame can only be sent through close(), which then waits for the client's answer by reading
    // the connection -- something a thread of its own already does. send_frame() only sends; it is private, and an
    // explicit instantiation may name it.
    namespace
    {
        template <auto Member>
        struct SendFrame
        {
            friend bool sendFrame(httplib::ws::WebSocket& ws, httplib::ws::Opcode opcode, const char* data, std::size_t size)
            {
                return (ws.*Member)(opcode, data, size, true);
            }
        };
        bool sendFrame(httplib::ws::WebSocket& ws, httplib::ws::Opcode opcode, const char* data, std::size_t size);
        template struct SendFrame<&httplib::ws::WebSocket::send_frame>;

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // What concerns the connection between two, not who is at its ends.
        bool isHopByHop(const std::string& name)
        {
            static const std::array<const char*, 9> names = { "connection", "keep-alive", "proxy-authenticate", "proxy-authorization", "proxy-connection",
                                                              "te", "trailer", "transfer-encoding", "upgrade" };
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        constexpr const char* kOurCookies = "themisto-";

        std::string withoutOurCookies(const std::string& header)
        {
            std::string kept;
            for (std::size_t from = 0; from < header.size();)
            {
                std::size_t end = header.find(';', from);
                if (end == std::string::npos) end = header.size();
                const std::size_t start = header.find_first_not_of(' ', from);
                if (start < end && !header.substr(start, end - start).starts_with(kOurCookies))
                {
                    kept += (kept.empty() ? "" : "; ") + header.substr(start, end - start);
                }
                from = end + 1;
            }
            return kept;
        }
    }

    void sendClose(httplib::ws::WebSocket& ws, int code, const std::string& reason)
    {
        std::string payload;
        payload += static_cast<char>((code >> 8) & 0xff);
        payload += static_cast<char>(code & 0xff);
        payload += reason.substr(0, 120); // a control frame holds 125 bytes
        sendFrame(ws, httplib::ws::Opcode::Close, payload.data(), payload.size());
    }

    void AppProxy::mount(httplib::Server& server, const std::string& route)
    {
        const std::string app = route + "apps/([^/]+)(/.*)";
        // Without its slash an address would have the page's relative ones go astray.
        server.Get(route + "apps/([^/]+)", [this](const httplib::Request& req, httplib::Response& res) {
            const std::string name = req.matches[1];
            if (!m_host.isPublic(name)) return m_settings.sendError(res, 404, "There is no such app.");
            const std::size_t query = req.target.find('?');
            res.set_redirect(m_settings.base + "apps/" + name + "/" + (query == std::string::npos ? "" : req.target.substr(query)));
        });
        server.Get(app, [this](const httplib::Request& req, httplib::Response& res) { pass(req, res, ""); });
        server.Options(app, [this](const httplib::Request& req, httplib::Response& res) { pass(req, res, ""); });
        const auto withBody = [this](const httplib::Request& req, httplib::Response& res, const httplib::ContentReader& read) {
            // As it came: a form's parts, or something compressed, are the app's to read. (The library takes them apart
            // by these headers. The request is its own, and not const there.)
            auto& own = const_cast<httplib::Request&>(req);
            httplib::Headers aside;
            for (const char* name : { "Content-Type", "Content-Encoding" })
            {
                if (!req.has_header(name)) continue;
                aside.emplace(name, req.get_header_value(name));
                own.headers.erase(name);
            }
            std::string body;
            const bool all = read([&](const char* data, std::size_t size) {
                body.append(data, size);
                return true;
            });
            own.headers.merge(aside);
            if (all) pass(req, res, std::move(body));
            else if (res.status < 400) res.status = 400;
        };
        server.Post(app, withBody);
        server.Put(app, withBody);
        server.Patch(app, withBody);
        server.Delete(app, withBody);
        server.WebSocket(app, [this](const httplib::Request& req, httplib::ws::WebSocket& ws) { passSocket(req, ws); });
    }

    std::string AppProxy::targetFor(const httplib::Request& req, const std::string& name) const
    {
        const std::string before = m_settings.base + "apps/" + name;
        if (!req.target.starts_with(before + "/")) return "";
        std::string target = req.target.substr(before.size());
        const std::size_t query = target.find('?');
        if (query == std::string::npos) return target;
        std::string kept;
        for (std::size_t from = query + 1; from <= target.size();)
        {
            const std::size_t end = std::min(target.find('&', from), target.size());
            const std::string part = target.substr(from, end - from);
            if (!(part.starts_with("token=") && m_settings.isOurToken(percentDecode(part.substr(6))))) kept += (kept.empty() ? "" : "&") + part;
            from = end + 1;
        }
        return target.substr(0, query) + (kept.empty() ? "" : "?" + kept);
    }

    httplib::Headers AppProxy::headersFor(const httplib::Request& req, const std::string& name) const
    {
        const std::string connection = lower(req.get_header_value("Connection")); // names more of its kind
        httplib::Headers headers;
        for (const auto& [key, value] : req.headers)
        {
            const std::string header = lower(key);
            if (isHopByHop(header) || header == "host" || header == "content-length" || header == "expect" || header.starts_with("sec-websocket-") ||
                header == "accept-encoding" || header == "x-forwarded-prefix" || (header != "cookie" && connection.contains(header))) continue;
            if (header == "authorization")
            {
                const std::string secret = value.contains(' ') ? value.substr(value.find(' ') + 1) : value;
                if (m_settings.isOurToken(secret)) continue;
            }
            if (header == "cookie")
            {
                if (const std::string cookies = withoutOurCookies(value); !cookies.empty()) headers.emplace(key, cookies);
                continue;
            }
            if (header == "x-forwarded-for") continue; // (below)
            headers.emplace(key, value);
        }
        // (what the client library here could not pass on as it is, brotli, is not asked for)
        headers.emplace("Accept-Encoding", req.get_header_value("Accept-Encoding").contains("gzip") ? "gzip" : "identity");
        const std::string before = req.get_header_value("X-Forwarded-For");
        headers.emplace("X-Forwarded-For", (before.empty() ? "" : before + ", ") + req.remote_addr);
        if (!req.has_header("X-Forwarded-Host")) headers.emplace("X-Forwarded-Host", req.get_header_value("Host"));
        if (!req.has_header("X-Forwarded-Proto")) headers.emplace("X-Forwarded-Proto", "http");
        headers.emplace("X-Forwarded-Prefix", m_settings.base + "apps/" + name);
        return headers;
    }

    void AppProxy::pass(const httplib::Request& req, httplib::Response& res, std::string body)
    {
        const std::string name = req.matches[1];
        const std::string cookie = kOurCookies + std::string("app-") + name;
        const std::string before = cookieValue(req.get_header_value("Cookie"), cookie).value_or("");
        const std::string target = targetFor(req, name);
        httplib::Headers headers = headersFor(req, name);
        if (body.empty() && (req.method == "POST" || req.method == "PUT" || req.method == "PATCH")) headers.emplace("Content-Length", "0");
        const std::string type = req.get_header_value("Content-Type");
        // (an address with needless escapes in the part that is ours is nobody's)
        if (target.empty()) return m_settings.sendError(res, 404, "There is no such app.");

        std::shared_ptr<AppHost::Visit> visit;
        std::shared_ptr<httplib::Client> client;
        std::shared_ptr<httplib::ClientImpl::StreamHandle> answer;
        for (int attempt = 1;; ++attempt)
        {
            try
            {
                visit = m_host.visit(name, before, false, req.is_connection_closed);
            }
            catch (const CallError& e)
            {
                if (e.status == 503) res.set_header("Retry-After", "5");
                return m_settings.sendError(res, e.status, e.status == 404 ? "There is no such app." : "The app could not be started. Try again in a moment.");
            }
            client = std::make_shared<httplib::Client>("127.0.0.1", visit->port());
            client->set_connection_timeout(5);
            client->set_read_timeout(3600); // a download may take as long to make
            client->set_write_timeout(60);
            client->set_tcp_nodelay(true);
            client->set_payload_max_length((std::numeric_limits<std::size_t>::max)());
            answer = std::make_shared<httplib::ClientImpl::StreamHandle>(client->open_stream(req.method, target, {}, headers, body, type));
            // Its process may have ended just now, and nobody noticed yet: what only reads can be asked of the next one.
            if (answer->is_valid() || attempt == 2 || (req.method != "GET" && req.method != "HEAD")) break;
            visit.reset();
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        if (!answer->is_valid())
        {
            return m_settings.sendError(res, 502, "The app did not answer. Try again in a moment.");
        }

        // From here on the answer is the app's: nothing is to be cut out of it, or compressed, for this request's headers.
        auto& own = const_cast<httplib::Request&>(req);
        own.ranges.clear();
        own.headers.erase("Accept-Encoding");

        res.status = answer->response->status;
        const std::string there = "http://127.0.0.1:" + std::to_string(visit->port());
        const std::string prefix = m_settings.base + "apps/" + name;
        std::optional<std::string> contentType;
        std::optional<std::size_t> length;
        for (const auto& [key, value] : answer->response->headers)
        {
            const std::string header = lower(key);
            if (isHopByHop(header)) continue;
            if (header == "content-length") length = static_cast<std::size_t>(std::stoull(value));
            else if (header == "content-type") contentType = value;
            else if (header == "set-cookie" && value.starts_with(kOurCookies)) continue;
            else if (header == "location")
            {
                std::string to = value.starts_with(there) ? value.substr(there.size()) : value;
                if (to.empty()) to = "/";
                res.headers.emplace(key, to.starts_with('/') && !to.starts_with("//") ? prefix + to : to);
            }
            else res.headers.emplace(key, value);
        }
        if (visit->processId() != before)
        {
            res.headers.emplace("Set-Cookie", cookie + "=" + visit->processId() + "; Path=" + prefix + "/; HttpOnly; SameSite=Lax" +
                                              (req.get_header_value("X-Forwarded-Proto").starts_with("https") ? "; Secure" : ""));
        }

        if (req.method == "HEAD" || res.status == 204 || res.status == 304 || length == 0u)
        {
            if (contentType) res.headers.emplace("Content-Type", *contentType);
            if (req.method == "HEAD" && length) res.headers.emplace("Content-Length", std::to_string(*length));
            return;
        }
        // (they hold the process, too, until it is all sent)
        const auto buffer = std::make_shared<std::vector<char>>(64 * 1024);
        if (length)
        {
            res.set_content_provider(*length, contentType.value_or(""), [client, answer, visit, buffer](std::size_t, std::size_t left, httplib::DataSink& sink) {
                const auto size = answer->read(buffer->data(), (std::min)(buffer->size(), left));
                return size > 0 && sink.write(buffer->data(), static_cast<std::size_t>(size));
            });
        }
        else
        {
            res.set_chunked_content_provider(contentType.value_or(""), [client, answer, visit, buffer](std::size_t, httplib::DataSink& sink) {
                const auto size = answer->read(buffer->data(), buffer->size());
                if (size < 0) return false;
                if (size == 0) sink.done();
                return size == 0 || sink.write(buffer->data(), static_cast<std::size_t>(size));
            });
        }
        if (!contentType) res.headers.erase("Content-Type");
    }

    void AppProxy::passSocket(const httplib::Request& req, httplib::ws::WebSocket& ws)
    {
        const std::string name = req.matches[1];
        const std::string target = targetFor(req, name);
        std::shared_ptr<AppHost::Visit> visit;
        try
        {
            if (target.empty()) throw CallError(404, "there is no such app");
            const auto before = cookieValue(req.get_header_value("Cookie"), kOurCookies + std::string("app-") + name);
            visit = m_host.visit(name, before.value_or(""), true, req.is_connection_closed);
        }
        catch (const CallError& e)
        {
            ws.close(static_cast<httplib::ws::CloseStatus>(1011), e.what());
            return;
        }

        // `ws` ends with this function, and its lock is what the app's side, on a thread of its own, looks for it under.
        std::mutex mutex;
        bool open = true;
        bool left = false;
        std::condition_variable visitorLeft;
        const auto connection = HttpServer::connection();
        // On the app's side's thread.
        const auto closeVisitor = [&](int code, const std::string& reason) {
            std::unique_lock<std::mutex> lock(mutex);
            if (!std::exchange(open, false)) return;
            visit->appLeft();
            sendClose(ws, code, reason);
            // the visitor's browser answers with a Close of its own, which ends the loop below
            if (!visitorLeft.wait_for(lock, kCloseAnswerTime, [&] { return left; })) connection->end();
        };

        ix::WebSocket app;
        app.setUrl("ws://127.0.0.1:" + std::to_string(visit->port()) + target);
        ix::WebSocketHttpHeaders headers;
        for (const auto& [key, value] : headersFor(req, name)) headers[key] = value;
        app.setExtraHeaders(headers);
        app.disablePerMessageDeflate();
        app.disableAutomaticReconnection();
        app.setOnMessageCallback([&](const ix::WebSocketMessagePtr& message) {
            if (message->type == ix::WebSocketMessageType::Message)
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (!open) return;
                const bool sent = message->binary ? ws.send(message->str.data(), message->str.size()) : ws.send(message->str);
                if (sent) return;
                open = false;
                connection->end();
            }
            else if (message->type == ix::WebSocketMessageType::Close)
            {
                // what only says that there was no Close, or none with a code, can't be sent
                const int code = message->closeInfo.code;
                closeVisitor(code < 1000 || code == 1004 || code == 1005 || code == 1006 || code == 1015 ? 1001 : code, message->closeInfo.reason);
            }
            else if (message->type == ix::WebSocketMessageType::Error) closeVisitor(1011, "the app can't be reached");
        });
        if (const auto connected = app.connect(10); !connected.success)
        {
            ws.close(static_cast<httplib::ws::CloseStatus>(1011), "the app can't be reached");
            return;
        }
        app.start();

        m_activity.connectionOpened();
        std::string message;
        while (const auto kind = ws.read(message))
        {
            m_activity.touch();
            // (to an app that is gone it is not sent: closeVisitor() is on its way)
            if (kind == httplib::ws::Binary) app.sendBinary(message);
            else app.sendUtf8Text(message);
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            open = false;
            left = true;
        }
        visitorLeft.notify_all();
        app.stop();
        m_activity.connectionClosed();
    }
}
