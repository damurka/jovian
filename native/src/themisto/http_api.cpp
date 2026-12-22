#include "http_api.hpp"

#include "access.hpp"
#include "kernel_calls.hpp"
#include "python_packages.hpp"
#include "session_asks.hpp"

#include <chrono>
#include <stdexcept>

namespace themisto
{
    namespace
    {
        SessionOptions parseSessionOptions(const json& body)
        {
            SessionOptions options;
            options.kernelType = body.value("kernelType", "r");
            options.rHome = body.value("rHome", "");
            options.rPath = body.value("rPath", "");
            options.rLibs = body.value("rLibs", "");
            options.pandocPath = body.value("pandocPath", "");
            options.pythonHome = body.value("pythonHome", "");
            options.pythonPath = body.value("pythonPath", "");
            options.venvPath = body.value("venvPath", "");
            options.stataHome = body.value("stataHome", "");
            options.stataEdition = body.value("stataEdition", "");
            options.arkPath = body.value("arkPath", "");
            options.kernelName = body.value("kernelName", "");
            if (body.contains("kernelArgv") && body["kernelArgv"].is_array())
            {
                for (const auto& arg : body["kernelArgv"])
                {
                    if (arg.is_string())
                    {
                        options.kernelArgv.push_back(arg.get<std::string>());
                    }
                }
            }
            options.kernelInterruptMode = body.value("kernelInterruptMode", "");
            if (body.contains("kernelEnv") && body["kernelEnv"].is_object())
            {
                for (const auto& [name, value] : body["kernelEnv"].items())
                {
                    if (value.is_string())
                    {
                        options.kernelEnv[name] = value.get<std::string>();
                    }
                }
            }
            options.workingDirectory = body.value("workingDirectory", "");
            options.busyHelper = body.value("busyHelper", true);
            options.queueSize = body.value("queueSize", options.queueSize);
            return options;
        }

        void sendJson(httplib::Response& res, int status, const json& body)
        {
            res.status = status;
            res.set_content(body.dump(), "application/json");
        }

        // What `ask` gives, JSON text already, or why there is none.
        void sendAnswer(httplib::Response& res, const std::function<std::string()>& ask)
        {
            try
            {
                res.set_content(ask(), "application/json");
            }
            catch (const CallError& e)
            {
                sendJson(res, e.status, { { "error", e.what() }, { "name", e.name } });
            }
            catch (const std::exception& e)
            {
                sendJson(res, 400, { { "error", e.what() } });
            }
        }

        // `timeout` in the query (ms); and no longer than the client is there.
        Ask askOf(const httplib::Request& req, std::string what, json args = json::object())
        {
            Ask ask;
            ask.sessionId = req.matches[1];
            ask.what = std::move(what);
            ask.args = std::move(args);
            if (req.has_param("timeout")) ask.timeoutMs = std::stoll(req.get_param_value("timeout"));
            ask.cancelled = req.is_connection_closed;
            return ask;
        }
    }

    // A WebSocket's Close frame can only be sent through close(), which then
    // waits for the client's answer by reading the connection -- something a
    // thread of its own already does (serveWebSocket()). send_frame() only
    // sends; it is private, and an explicit instantiation may name it.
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

        void sendClose(httplib::ws::WebSocket& ws, int code, const std::string& reason)
        {
            std::string payload;
            payload += static_cast<char>((code >> 8) & 0xff);
            payload += static_cast<char>(code & 0xff);
            payload += reason.substr(0, 120); // a control frame holds 125 bytes
            sendFrame(ws, httplib::ws::Opcode::Close, payload.data(), payload.size());
        }

        void refuse(httplib::Response& res, int status, const std::string& why)
        {
            // "error" is what our own clients read, "message" what Jupyter's do
            sendJson(res, status, { { "error", why }, { "message", why } });
        }

        // The page a person sees, `body` being HTML of our own.
        void sendPage(httplib::Response& res, int status, const std::string& body)
        {
            res.status = status;
            res.set_header("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'");
            res.set_header("Cache-Control", "no-store");
            res.set_content("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
                            "<title>Themisto</title><style>body{font:16px system-ui;margin:15vh auto;max-width:22rem;padding:0 1rem}"
                            "input,button{font:inherit;display:block;width:100%;box-sizing:border-box;padding:.5rem;margin:.5rem 0}"
                            "p.error{color:#b00020}</style></head><body><h1>Themisto</h1>" + body + "</body></html>",
                            "text/html; charset=utf-8");
        }

        std::string escapeHtml(const std::string& text)
        {
            std::string escaped;
            for (char c : text)
            {
                switch (c)
                {
                case '&': escaped += "&amp;"; break;
                case '<': escaped += "&lt;"; break;
                case '>': escaped += "&gt;"; break;
                case '"': escaped += "&quot;"; break;
                default: escaped += c;
                }
            }
            return escaped;
        }

        bool isUpgrade(const httplib::Request& req)
        {
            return req.has_header("Sec-WebSocket-Key");
        }
    }

    HttpApi::HttpApi(SessionRegistry& registry, Activity& activity, ServerOptions options)
        : m_registry(registry), m_activity(activity), m_options(std::move(options)), m_route(regexEscape(m_options.base)), m_rPackages(registry)
    {
        // Every request, a WebSocket's included, is looked at here first.
        m_server.set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) { return admit(req, res); });
        m_server.set_tcp_nodelay(true);
        m_server.set_payload_max_length(256u << 20);
        m_server.set_write_timeout(60);
        // A WebSocket keeps a thread for as long as it is open.
        m_server.new_task_queue = [] { return new httplib::ThreadPool(8, 1024); };

        mountSessions();
        mountKernelCalls();
        mountInstalls();
        if (m_options.webSockets) mountWebSockets();
        if (m_options.jupyterRoot)
        {
            m_jupyter = std::make_unique<JupyterApi>(registry, activity, *m_options.jupyterRoot);
            m_jupyter->mount(m_server, m_options.base, [this](const httplib::Request& req) { return identify(req).value_or(Identity{ "user" }); });
        }
        if (hasLoginPage()) mountLogin();
        if (m_options.hub) mountHubLogin();
    }

    HttpApi::HandlerResponse HttpApi::admit(const httplib::Request& req, httplib::Response& res)
    {
        const std::string origin = req.get_header_value("Origin");
        const std::string host = req.get_header_value("Host");
        if (!origin.empty())
        {
            if (!m_options.origins.allows(origin, host))
            {
                refuse(res, 403, m_options.origins.any() ? "requests from pages of " + origin + " are not accepted (see --allow-origin)"
                                                         : "requests from web pages are not accepted");
                return HandlerResponse::Handled;
            }
            if (!OriginPolicy::same(origin, host))
            {
                res.set_header("Access-Control-Allow-Origin", origin);
                res.set_header("Vary", "Origin");
                if (req.method == "OPTIONS" && req.has_header("Access-Control-Request-Method"))
                {
                    res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, PATCH, DELETE");
                    res.set_header("Access-Control-Allow-Headers", "Authorization, Content-Type, X-XSRFToken");
                    res.set_header("Access-Control-Max-Age", "600");
                    res.status = 204;
                    return HandlerResponse::Handled;
                }
            }
        }

        // What someone not logged in yet needs
        const bool open = (hasLoginPage() && req.path == m_options.base + "login") ||
                          (m_options.hub && req.path == percentDecode(m_options.hub->settings().callbackUrl));
        if (open) return HandlerResponse::Unhandled;

        if (identify(req))
        {
            m_activity.touch();
            return HandlerResponse::Unhandled;
        }

        // A person's browser is shown where to log in; anything else is told no.
        if (req.method == "GET" && !isUpgrade(req) && req.get_header_value("Accept").find("text/html") != std::string::npos)
        {
            const std::string next = percentEncode(req.path);
            if (hasLoginPage())
            {
                res.set_redirect(m_options.base + "login?next=" + next);
                return HandlerResponse::Handled;
            }
            if (m_options.hub)
            {
                // The state comes back from the hub, and must match the cookie of the browser that set out.
                const std::string state = access::newToken() + "." + next;
                res.set_header("Set-Cookie", cookie(req, cookieName() + "-state", state));
                res.set_redirect(m_options.hub->loginUrl(state));
                return HandlerResponse::Handled;
            }
        }
        refuse(res, 401, "missing or wrong access token");
        return HandlerResponse::Handled;
    }

    std::optional<Identity> HttpApi::identify(const httplib::Request& req)
    {
        if (m_options.authenticators.empty()) return Identity{ "user" };

        for (const auto& token : { access::bearerToken(req.get_header_value("Authorization")), access::queryParameter(req.target, "token") })
        {
            if (!token) continue;
            for (const auto& authenticator : m_options.authenticators)
            {
                if (auto identity = authenticator->fromToken(*token)) return identity;
            }
        }

        // A login's cookie, which the browser sends with every request to this server, whichever page made it: so
        // one that does something, or opens a WebSocket (which no other rule of the browser's stops), has to come
        // from a page we trust, and say so.
        auto value = cookieValue(req.get_header_value("Cookie"), cookieName());
        if (!value) return std::nullopt;
        const bool harmless = (req.method == "GET" || req.method == "HEAD") && !isUpgrade(req);
        const std::string origin = req.get_header_value("Origin");
        if (!(harmless && origin.empty()) && !m_options.origins.trusts(origin, req.get_header_value("Host"))) return std::nullopt;
        auto login = m_logins.find(*value);
        if (!login) return std::nullopt;
        // the hub may have logged the user out, or taken their access away, since
        if (!login->hubToken.empty()) return m_options.hub ? m_options.hub->fromToken(login->hubToken) : std::nullopt;
        return login->identity;
    }

    std::string HttpApi::cookieName() const
    {
        // cookies are shared by all the ports of a host
        return "themisto-" + std::to_string(m_port);
    }

    std::string HttpApi::cookie(const httplib::Request& req, const std::string& name, const std::string& value) const
    {
        std::string text = name + "=" + value + "; Path=" + m_options.base + "; HttpOnly; SameSite=Lax";
        if (value.empty()) text += "; Max-Age=0";
        if (req.get_header_value("X-Forwarded-Proto").starts_with("https")) text += "; Secure";
        return text;
    }

    void HttpApi::mountLogin()
    {
        auto page = [this](httplib::Response& res, int status, const std::string& next, const std::string& error) {
            sendPage(res, status, (error.empty() ? "" : "<p class=\"error\" role=\"alert\">" + error + "</p>") +
                "<form method=\"post\"><label for=\"password\">Password or token</label>"
                "<input id=\"password\" name=\"password\" type=\"password\" autocomplete=\"current-password\" autofocus required>"
                "<input name=\"next\" type=\"hidden\" value=\"" + escapeHtml(next) + "\"><button>Log in</button></form>");
        };
        m_server.Get(m_route + "login", [this, page](const httplib::Request& req, httplib::Response& res) {
            page(res, 200, localRedirect(req.get_param_value("next"), m_options.base), "");
        });
        // A form (from the page above: goes on to `next`) or JSON {"password": ...} (answered with JSON).
        m_server.Post(m_route + "login", [this, page](const httplib::Request& req, httplib::Response& res) {
            const json body = json::parse(req.body, nullptr, false);
            const bool form = !body.is_object();
            const std::string next = localRedirect(req.get_param_value("next"), m_options.base);
            auto fail = [&](int status, const std::string& why) {
                if (form) page(res, status, next, why);
                else refuse(res, status, why);
            };
            // a login forced on a browser by another site would have its user work in someone else's name
            if (const std::string origin = req.get_header_value("Origin"); !origin.empty() && !m_options.origins.trusts(origin, req.get_header_value("Host")))
            {
                return fail(403, "This page may not log in here.");
            }
            if (m_limiter.blocked(req.remote_addr)) return fail(429, "Too many wrong passwords. Try again in a minute.");
            const std::string secret = form ? req.get_param_value("password") : body.value("password", json()).is_string() ? body["password"].get<std::string>() : "";
            for (const auto& authenticator : m_options.authenticators)
            {
                auto identity = secret.empty() ? std::nullopt : authenticator->fromLogin(secret);
                if (!identity) continue;
                res.set_header("Set-Cookie", cookie(req, cookieName(), m_logins.add({ *identity, "" })));
                if (form) res.set_redirect(next, 303);
                else sendJson(res, 200, { { "name", identity->name } });
                return;
            }
            m_limiter.failed(req.remote_addr);
            fail(401, "Wrong password or token.");
        });
    }

    void HttpApi::mountHubLogin()
    {
        m_server.Get(regexEscape(percentDecode(m_options.hub->settings().callbackUrl)), [this](const httplib::Request& req, httplib::Response& res) {
            const std::string stateCookie = cookieName() + "-state";
            const std::string state = req.get_param_value("state");
            const auto expected = cookieValue(req.get_header_value("Cookie"), stateCookie);
            if (state.empty() || !expected || !access::tokenMatches(state, *expected))
            {
                return sendPage(res, 400, "<p>This login did not start in this browser, or took too long.</p><p><a href=\"" + escapeHtml(m_options.base) + "\">Try again</a></p>");
            }
            auto token = m_options.hub->tokenForCode(req.get_param_value("code"));
            auto identity = token ? m_options.hub->fromToken(*token) : std::nullopt;
            if (!identity) return sendPage(res, 403, "<p>JupyterHub does not let you use this server.</p>");
            res.set_header("Set-Cookie", cookie(req, cookieName(), m_logins.add({ *identity, *token })));
            res.set_header("Set-Cookie", cookie(req, stateCookie, ""));
            res.set_redirect(localRedirect(percentDecode(state.substr(state.find('.') + 1)), m_options.base));
        });
    }

    void HttpApi::serveWebSocket(httplib::ws::WebSocket& ws, const std::string& sessionId, ClientConnection::Protocol protocol)
    {
        // `ws` ends with this function, the outbox's thread may not have: it looks here first.
        struct Socket
        {
            std::mutex mutex;
            httplib::ws::WebSocket* ws;
        };
        auto socket = std::make_shared<Socket>();
        socket->ws = &ws;

        Outbox::Transport transport;
        transport.send = [socket](const std::string& data, bool binary) {
            std::lock_guard<std::mutex> lock(socket->mutex);
            if (!socket->ws) return;
            const bool sent = binary ? socket->ws->send(data.data(), data.size()) : socket->ws->send(data);
            // Half a message may be out: nothing that followed would make sense to the client.
            if (!sent) socket->ws = nullptr;
        };
        transport.buffered = [] { return std::size_t(0); }; // send() returns once it is sent
        transport.close = [socket](int code, const std::string& reason) {
            std::lock_guard<std::mutex> lock(socket->mutex);
            // the client answers with a Close of its own, which ends the loop below
            if (socket->ws) sendClose(*socket->ws, code, reason);
        };

        m_activity.connectionOpened();
        {
            ClientConnection client(m_registry, sessionId, protocol, std::move(transport), m_options.maxQueuedBytes);
            std::string message;
            while (auto kind = ws.read(message))
            {
                m_activity.touch();
                client.receive(message, kind == httplib::ws::Binary);
            }
        }
        m_activity.connectionClosed();
        std::lock_guard<std::mutex> lock(socket->mutex);
        socket->ws = nullptr;
    }

    void HttpApi::mountWebSockets()
    {
        m_server.WebSocket(m_route + "sessions/([^/]+)/messages/?", [this](const httplib::Request& req, httplib::ws::WebSocket& ws) {
            serveWebSocket(ws, req.matches[1], ClientConnection::Protocol::Native);
        });
        if (!m_options.jupyterRoot) return;
        m_server.WebSocket(m_route + "api/kernels/([^/]+)/channels", [this](const httplib::Request& req, httplib::ws::WebSocket& ws) {
            serveWebSocket(ws, req.matches[1], ClientConnection::Protocol::Jupyter);
        });
    }

    void HttpApi::mountSessions()
    {
        // What a person who opens the address sees.
        m_server.Get(m_route, [this](const httplib::Request& req, httplib::Response& res) {
            if (req.get_header_value("Accept").find("text/html") == std::string::npos)
            {
                return sendJson(res, 200, { { "name", "themisto" }, { "api", kApiVersion }, { "sessions", m_registry.sessions().size() } });
            }
            sendPage(res, 200, "<p>The kernel supervisor is running, with " + std::to_string(m_registry.sessions().size()) +
                               " kernel(s). It has no pages of its own: connect to it from an application" +
                               (m_options.jupyterRoot ? ", or from any that takes a Jupyter Server's address" : "") + ".</p>");
        });

        m_server.Get(m_route + "kernelspecs", [this](const httplib::Request&, httplib::Response& res) {
            json list = json::array();
            for (const KernelSpec& spec : m_registry.kernelSpecs().list())
            {
                list.push_back({ { "name", spec.name }, { "displayName", spec.displayName }, { "language", spec.language },
                                 { "kernelType", spec.kernelType }, { "usable", spec.usable }, { "problem", spec.problem } });
            }
            sendJson(res, 200, { { "kernelspecs", list } });
        });

        m_server.Get(m_route + "runtimes/([a-z]+)", [this](const httplib::Request& req, httplib::Response& res) {
            const auto found = findInstalled(req.matches[1], req.get_param_value("home"), req.get_param_value("minVersion"));
            if (found) sendJson(res, 200, *found);
            else sendJson(res, 404, { { "error", "ask for r, python, stata, ark or jupyter" } });
        });

        m_server.Post(m_route + "sessions", [this](const httplib::Request& req, httplib::Response& res) {
            json body = json::object();
            try
            {
                if (!req.body.empty())
                {
                    body = json::parse(req.body);
                }
            }
            catch (const std::exception&)
            {
                sendJson(res, 400, { { "error", "invalid JSON body" } });
                return;
            }

            SessionOptions options = parseSessionOptions(body);
            std::string error;
            std::string id = m_registry.createSession(options, error, req.is_connection_closed);
            if (id.empty())
            {
                sendJson(res, 500, { { "error", error } });
                return;
            }
            auto session = m_registry.getSession(id);
            sendJson(res, 200, session ? sessionToJson(*session)
                                       : json{ { "sessionId", id }, { "status", "ready" }, { "kernelType", options.kernelType } });
        });

        // Stops every session and then the supervisor itself (answered
        // first; the stopping happens on main.cpp's thread).
        m_server.Post(m_route + "shutdown", [this](const httplib::Request&, httplib::Response& res) {
            const std::string body = json{ { "status", "shutting down" } }.dump();
            // (the last function is called once the answer has gone out: this process may end right after)
            res.set_content_provider(body.size(), "application/json",
                [body](std::size_t offset, std::size_t length, httplib::DataSink& sink) { return sink.write(body.data() + offset, length); },
                [this](bool) { if (m_onShutdown) m_onShutdown(); });
        });

        m_server.Get(m_route + "sessions", [this](const httplib::Request&, httplib::Response& res) {
            sendJson(res, 200, { { "sessions", m_registry.listSessions() } });
        });

        m_server.Get(m_route + R"(sessions/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
            auto session = m_registry.getSession(req.matches[1]);
            if (!session)
            {
                sendJson(res, 404, { { "error", "session not found" } });
                return;
            }
            sendJson(res, 200, sessionToJson(*session));
        });

        m_server.Delete(m_route + R"(sessions/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
            std::string id = req.matches[1];
            if (!m_registry.stopSession(id))
            {
                sendJson(res, 404, { { "error", "session not found" } });
                return;
            }
            sendJson(res, 200, { { "sessionId", id }, { "status", "stopped" } });
        });

        m_server.Post(m_route + R"(sessions/([^/]+)/restart)", [this](const httplib::Request& req, httplib::Response& res) {
            // An optional JSON body, same shape as POST /sessions, lets a
            // restart switch R installations (e.g. a different rHome) for
            // an existing session in place -- an empty body (or {}) preserves
            // the old behavior of just reusing whatever options this session
            // was originally created with.
            std::optional<SessionOptions> newOptions;
            if (!req.body.empty())
            {
                json body;
                try
                {
                    body = json::parse(req.body);
                }
                catch (const std::exception&)
                {
                    sendJson(res, 400, { { "error", "invalid JSON body" } });
                    return;
                }
                if (!body.empty()) newOptions = parseSessionOptions(body);
            }

            std::string error;
            std::string id = m_registry.restartSession(req.matches[1], error, newOptions);
            if (id.empty())
            {
                sendJson(res, 500, { { "error", error } });
                return;
            }
            auto session = m_registry.getSession(id);
            sendJson(res, 200, session ? sessionToJson(*session) : json{ { "sessionId", id }, { "status", "ready" } });
        });
    }

    // What Themisto asks a session's kernel itself: its variables, its tables, what only an R session can do.
    void HttpApi::mountKernelCalls()
    {
        // In its turn among what the clients run there (session_asks.hpp).
        for (const char* what : { "variables", "loaded-packages", "history" })
        {
            m_server.Get(m_route + "sessions/([^/]+)/" + what, [this, what](const httplib::Request& req, httplib::Response& res) {
                sendAnswer(res, [&] { return prepare(m_registry, askOf(req, what))(); });
            });
        }

        m_server.Get(m_route + R"(sessions/([^/]+)/table)", [this](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                json args = json::object();
                if (req.has_param("name")) args["name"] = req.get_param_value("name");
                for (const char* number : { "start", "count" })
                {
                    if (req.has_param(number)) args[number] = std::stoll(req.get_param_value(number));
                }
                for (std::size_t i = 0; i < req.get_param_value_count("variable"); ++i) args["variables"].push_back(req.get_param_value("variable", i));
                if (req.has_param("formatted")) args["formatted"] = req.get_param_value("formatted") == "true";
                return prepare(m_registry, askOf(req, "table", std::move(args)))();
            });
        });

        // A method of hera's, the body being its arguments: var_list, pkg_list, is_installed, help_url, ...
        m_server.Post(m_route + R"(sessions/([^/]+)/r/([a-z_]+))", [this](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const json args = req.body.empty() ? json::object() : json::parse(req.body);
                return prepare(m_registry, askOf(req, "r", { { "method", req.matches[2].str() }, { "args", args } }))();
            });
        });

        // A Shiny app from a directory: answered once it takes connections. The session is busy with it from then on.
        m_server.Post(m_route + R"(sessions/([^/]+)/shiny)", [this](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] { return prepare(m_registry, askOf(req, "shiny", json::parse(req.body)))(); });
        });
    }

    // Installs, answered while they run: a JSON object on each line, {"type": "output", "line": ...}, {"type":
    // "progress", "phase": ...} and at the end {"type": "result", ...} or {"type": "error", "name": ..., "message": ...}.
    // An empty line now and then says that it is still at work.
    void HttpApi::mountInstalls()
    {
        using Install = std::function<json(const json& request, const InstallReport& report)>;
        auto mount = [this](const std::string& path, Install install) {
            m_server.Post(m_route + path, [this, install](const httplib::Request& req, httplib::Response& res) {
                json request = json::parse(req.body, nullptr, false);
                if (!request.is_object()) return sendJson(res, 400, { { "error", "invalid JSON body" } });
                res.set_header("Cache-Control", "no-store");
                res.set_header("X-Accel-Buffering", "no");
                res.set_chunked_content_provider("application/x-ndjson",
                    [this, install, request = std::move(request), gone = req.is_connection_closed](std::size_t, httplib::DataSink& sink) {
                        // a client waits for this, however long it takes: not idle
                        m_activity.connectionOpened();
                        auto spoke = std::chrono::steady_clock::now();
                        auto write = [&](const std::string& line) {
                            spoke = std::chrono::steady_clock::now();
                            sink.write(line.data(), line.size());
                        };
                        auto send = [&](json event, const char* type) {
                            event["type"] = type;
                            write(event.dump(-1, ' ', false, json::error_handler_t::replace) + "\n");
                        };
                        InstallReport report;
                        report.output = [&](const std::string& line) { send({ { "line", line } }, "output"); };
                        report.progress = [&](const json& progress) { send(progress, "progress"); };
                        report.cancelled = [&] {
                            if (std::chrono::steady_clock::now() - spoke > std::chrono::seconds(15)) write("\n");
                            return m_registry.stopping() || gone();
                        };
                        try
                        {
                            send(install(request, report), "result");
                        }
                        catch (const CallError& e)
                        {
                            json event = { { "name", e.name }, { "message", e.what() } };
                            if (!e.sessions.empty()) event["sessions"] = e.sessions;
                            send(event, "error");
                        }
                        catch (const std::exception& e)
                        {
                            send({ { "name", "Error" }, { "message", e.what() } }, "error");
                        }
                        m_activity.connectionClosed();
                        sink.done();
                        return true;
                    });
            });
        };
        mount("installs/r", [this](const json& request, const InstallReport& report) { return m_rPackages.ensure(request, report); });
        mount("installs/python", [this](const json& request, const InstallReport& report) {
            const LibrarySessions sessions = pythonSessions(m_registry);
            return ensurePythonPackages(&sessions, request, report);
        });
        mount("installs/python-environment", [this](const json& request, const InstallReport& report) {
            const LibrarySessions sessions = pythonSessions(m_registry);
            ensurePythonEnvironment(&sessions, request, report);
            return json::object();
        });
    }

    HttpApi::~HttpApi()
    {
        stop();
    }

    int HttpApi::start()
    {
        m_port = m_options.port;
        const bool bound = m_port == 0 ? (m_port = m_server.bind_to_any_port(m_options.host)) > 0
                                       : m_server.bind_to_port(m_options.host, m_port);
        if (!bound)
        {
            throw std::runtime_error("can't listen on " + m_options.host + ":" + std::to_string(m_options.port) + " (is it in use?)");
        }
        m_serverThread = std::thread([this]() { m_server.listen_after_bind(); });
        return m_port;
    }

    void HttpApi::stop()
    {
        if (m_server.is_running())
        {
            m_server.stop();
        }
        if (m_serverThread.joinable())
        {
            m_serverThread.join();
        }
    }
}
