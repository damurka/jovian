#include "http_api.hpp"

#include "access.hpp"
#include "app_proxy.hpp"
#include "kernel_calls.hpp"
#include "page.hpp"
#include "python_packages.hpp"
#include "session_asks.hpp"

#include <chrono>
#include <condition_variable>
#include <stdexcept>

namespace themisto
{
    namespace
    {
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
                std::string answer = ask();
                if (!answer.empty()) res.set_content(std::move(answer), "application/json"); // else it is on its way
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

    namespace
    {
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
            res.set_content(pageOf(body), "text/html; charset=utf-8");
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

    namespace
    {
        // As long as a file's may be on Linux
        constexpr std::size_t kMaxPath = 4096;

        ServerOptions completed(ServerOptions options)
        {
            if (options.publicBase.empty()) options.publicBase = escapePath(options.base);
            return options;
        }
    }

    HttpApi::HttpApi(SessionRegistry& registry, Activity& activity, ServerOptions options)
        : m_registry(registry), m_activity(activity), m_options(completed(std::move(options))), m_route(regexEscape(m_options.base)), m_rPackages(registry)
    {
        // Every request, a WebSocket's included, is looked at here first.
        m_server.set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) { return admit(req, res); });
        m_server.set_exception_handler([](const httplib::Request&, httplib::Response& res, std::exception_ptr thrown) {
            try
            {
                std::rethrow_exception(thrown);
            }
            catch (const std::exception& e)
            {
                sendJson(res, isWrongJson(e) ? 400 : 500, { { "error", e.what() } });
            }
            catch (...)
            {
                sendJson(res, 500, { { "error", "unknown error" } });
            }
        });
        m_server.set_tcp_nodelay(true);
        m_server.set_payload_max_length(256u << 20);
        m_server.set_write_timeout(60);
        // A WebSocket keeps a thread for as long as it is open.
        m_server.new_task_queue = [] { return new httplib::ThreadPool(8, 1024); };

        mountSessions();
        mountKernelCalls();
        mountJobs();
        mountHistory();
        mountInstalls();
        if (m_options.webSockets) mountWebSockets();
        if (m_options.jupyterRoot)
        {
            m_jupyter = std::make_unique<JupyterApi>(registry, activity, *m_options.jupyterRoot);
            m_jupyter->mount(m_server, m_options.base, [this](const httplib::Request& req) { return identify(req).value_or(Identity{ "user" }); });
        }
        if (m_options.apps) mountApps();
        if (m_options.notebookPage) mountNotebook();
        if (hasLoginPage()) mountLogin();
        if (m_options.hub) mountHubLogin();
    }

    HttpApi::HandlerResponse HttpApi::admit(const httplib::Request& req, httplib::Response& res)
    {
        if (m_options.hub && !m_options.hub->version().empty()) res.set_header("X-JupyterHub-Version", m_options.hub->version());
        // The library matches the path with std::regex, which goes a call deeper for every character.
        if (req.path.size() > kMaxPath)
        {
            refuse(res, 414, "the address is too long");
            return HandlerResponse::Handled;
        }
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
                          (m_options.hub && req.path == percentDecode(m_options.hub->settings().callbackUrl)) ||
                          // the version, as a Jupyter Server gives it to anyone: what a health check (Kubernetes') asks for
                          (m_jupyter && req.method == "GET" && req.path == m_options.base + "api");
        if (open || isPublicApp(req)) return HandlerResponse::Unhandled;

        if (identify(req))
        {
            m_activity.touch();
            return HandlerResponse::Unhandled;
        }

        // A person's browser is shown where to log in; anything else is told no.
        if (cookieCounts(req) && req.method == "GET" && !isUpgrade(req) && req.get_header_value("Accept").find("text/html") != std::string::npos)
        {
            const std::string next = percentEncode(access::pathOf(req.target));
            if (hasLoginPage())
            {
                res.set_redirect(m_options.publicBase + "login?next=" + next);
                return HandlerResponse::Handled;
            }
            if (m_options.hub)
            {
                // The state comes back from the hub, and must match the cookie of the browser that set out.
                const std::string state = access::newToken() + "." + next;
                res.set_header("Set-Cookie", cookie(req, stateCookie(state), state) + "; Max-Age=900");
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
        if (!cookieCounts(req)) return std::nullopt;
        auto value = cookieValue(req.get_header_value("Cookie"), cookieName());
        if (!value) return std::nullopt;
        const bool harmless = (req.method == "GET" || req.method == "HEAD") && !isUpgrade(req);
        const std::string origin = req.get_header_value("Origin");
        if (!(harmless && origin.empty()) && !m_options.origins.trusts(origin, req.get_header_value("Host"))) return std::nullopt;
        auto login = m_logins.find(*value);
        if (!login) return std::nullopt;
        if (!login->hubSession.empty() && cookieValue(req.get_header_value("Cookie"), JupyterHub::kSessionCookie) != login->hubSession) return std::nullopt;
        // the hub may have logged the user out, or taken their access away, since
        if (!login->hubToken.empty()) return m_options.hub ? m_options.hub->fromToken(login->hubToken) : std::nullopt;
        return login->identity;
    }

    // With apps, the pages this server's address serves are the apps' too, and who logs in is a visitor of theirs: a
    // login is then for the apps alone, and whatever runs code takes the token itself, which no page is given.
    bool HttpApi::cookieCounts(const httplib::Request& req) const
    {
        return !m_options.apps || req.path == m_options.base || req.path.starts_with(m_options.base + "apps/");
    }

    bool HttpApi::isPublicApp(const httplib::Request& req) const
    {
        const std::string apps = m_options.base + "apps/";
        if (!m_options.apps || !req.path.starts_with(apps)) return false;
        const std::string name = req.path.substr(apps.size(), req.path.find('/', apps.size()) - apps.size());
        return m_options.apps->isPublic(name).value_or(false);
    }

    std::string HttpApi::cookieName() const
    {
        // cookies are shared by all the ports of a host
        return "themisto-" + std::to_string(m_port);
    }

    std::string HttpApi::cookie(const httplib::Request& req, const std::string& name, const std::string& value) const
    {
        std::string text = name + "=" + value + "; Path=" + m_options.publicBase + "; HttpOnly; SameSite=Lax";
        if (value.empty()) text += "; Max-Age=0";
        if (req.get_header_value("X-Forwarded-Proto").starts_with("https")) text += "; Secure";
        return text;
    }

    void HttpApi::mountApps()
    {
        AppProxy::Settings settings;
        settings.base = m_options.publicBase;
        settings.isOurToken = [this](const std::string& token) {
            return std::any_of(m_options.authenticators.begin(), m_options.authenticators.end(), [&](const auto& one) { return one->fromToken(token).has_value(); });
        };
        settings.sendError = [](httplib::Response& res, int status, const std::string& message) { sendPage(res, status, "<h1>Not now</h1><p>" + message + "</p>"); };
        m_appProxy = std::make_unique<AppProxy>(*m_options.apps, m_activity, std::move(settings));
        m_appProxy->mount(m_server, m_route);

        // For whoever runs the server. Not under apps/, where the apps have every name.
        const auto text = [](const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); };
        m_server.Get(m_route + "hosting/apps", [this, text](const httplib::Request&, httplib::Response& res) {
            sendAnswer(res, [&] { return text({ { "apps", m_options.apps->list() } }); });
        });
        m_server.Get(m_route + "hosting/apps/([^/]+)", [this, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] { return text(m_options.apps->about(req.matches[1])); });
        });
        m_server.Put(m_route + "hosting/apps/([^/]+)", [this, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                m_options.apps->put(req.matches[1], adrastea::parseJson(req.body, false));
                return text(m_options.apps->about(req.matches[1]));
            });
        });
        m_server.Delete(m_route + "hosting/apps/([^/]+)", [this, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                if (!m_options.apps->remove(req.matches[1])) throw CallError(404, "there is no app " + req.matches[1].str());
                return text({ { "name", req.matches[1].str() }, { "status", "removed" } });
            });
        });
        m_server.Post(m_route + "hosting/apps/([^/]+)/restart", [this, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                if (!m_options.apps->restart(req.matches[1])) throw CallError(404, "there is no app " + req.matches[1].str());
                return text(m_options.apps->about(req.matches[1]));
            });
        });
    }

    void HttpApi::mountLogin()
    {
        auto page = [this](httplib::Response& res, int status, const std::string& next, const std::string& error) {
            sendPage(res, status, "<h1>Log in to Jovian</h1><p>R, Python and Stata, ready to run.</p>" + (error.empty() ? "" : "<p class=\"error\" role=\"alert\">" + error + "</p>") +
                "<form method=\"post\"><label for=\"password\">Password or token</label>"
                "<input id=\"password\" name=\"password\" type=\"password\" autocomplete=\"current-password\" autofocus required>"
                "<input name=\"next\" type=\"hidden\" value=\"" + escapeHtml(next) + "\"><button>Log in</button></form>"
                "<details><summary>Where do I find it?</summary><p>Themisto prints its <code>token</code> when it starts. If you set a password, that works too. "
                "On someone else's server, ask them.</p></details>");
        };
        m_server.Get(m_route + "login", [this, page](const httplib::Request& req, httplib::Response& res) {
            page(res, 200, localRedirect(req.get_param_value("next"), m_options.publicBase), "");
        });
        // A form (from the page above: goes on to `next`) or JSON {"password": ...} (answered with JSON).
        m_server.Post(m_route + "login", [this, page](const httplib::Request& req, httplib::Response& res) {
            const json body = adrastea::parseJson(req.body, false);
            const bool form = !body.is_object();
            const std::string next = localRedirect(req.get_param_value("next"), m_options.publicBase);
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

    void HttpApi::mountNotebook()
    {
        m_server.Get(m_route + "notebook", [this](const httplib::Request&, httplib::Response& res) { res.set_redirect(m_options.publicBase + "notebook/"); });
        // Only a file's name, or one in assets/: no path leads anywhere else.
        m_server.Get(m_route + R"(notebook/((?:assets/)?[A-Za-z0-9_][A-Za-z0-9_.-]*)?)", [this](const httplib::Request& req, httplib::Response& res) {
            const std::string name = req.matches[1].matched ? req.matches[1].str() : "index.html";
            const std::filesystem::path file = std::filesystem::path(*m_options.notebookPage) / name;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(file, ec)) return refuse(res, 404, "there is no such page");
            res.set_header("X-Content-Type-Options", "nosniff");
            res.set_header("Referrer-Policy", "no-referrer");
            // The names in assets/ change with what is in them
            res.set_header("Cache-Control", name.starts_with("assets/") ? "private, max-age=31536000, immutable" : "no-cache");
            // An output's HTML runs in frame.html, any script in it: as a stranger's page, whoever opens it. The page itself
            // runs only its own scripts. ('unsafe-inline' for styles: CodeMirror's and KaTeX's.)
            res.set_header("Content-Security-Policy", name == "frame.html"
                ? "sandbox allow-scripts allow-popups allow-popups-to-escape-sandbox; frame-ancestors 'self'; default-src 'none'; "
                  "script-src 'unsafe-inline' 'unsafe-eval' https: blob: data:; style-src 'unsafe-inline' https:; img-src https: data: blob:; "
                  "font-src https: data:; media-src https: data: blob:; worker-src blob: data:"
                : "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' https: data:; font-src 'self'; "
                  "connect-src 'self'; frame-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
            res.set_file_content(file.string(), Contents::mimeType(file));
        });
    }

    std::string HttpApi::stateCookie(const std::string& state) const
    {
        return cookieName() + "-state-" + state.substr(0, 8);
    }

    void HttpApi::mountHubLogin()
    {
        m_server.Get(regexEscape(percentDecode(m_options.hub->settings().callbackUrl)), [this](const httplib::Request& req, httplib::Response& res) {
            const std::string state = req.get_param_value("state");
            const auto expected = cookieValue(req.get_header_value("Cookie"), stateCookie(state));
            if (state.empty() || !expected || !access::tokenMatches(state, *expected))
            {
                return sendPage(res, 400, "<h1>Log in again</h1><p>This login did not start in this browser, or took too long.</p><p><a href=\"" + escapeHtml(m_options.publicBase) + "\">Try again</a></p>");
            }
            auto token = m_options.hub->tokenForCode(req.get_param_value("code"));
            auto identity = token ? m_options.hub->fromToken(*token) : std::nullopt;
            if (!identity) return sendPage(res, 403, "<h1>No access</h1><p>JupyterHub does not let you use this server.</p>");
            res.set_header("Set-Cookie", cookie(req, cookieName(), m_logins.add({ *identity, *token, cookieValue(req.get_header_value("Cookie"), JupyterHub::kSessionCookie).value_or("") })));
            res.set_header("Set-Cookie", cookie(req, stateCookie(state), ""));
            res.set_redirect(localRedirect(percentDecode(state.substr(state.find('.') + 1)), m_options.publicBase));
        });
    }

    void HttpApi::serveWebSocket(httplib::ws::WebSocket& ws, const std::string& sessionId, ClientConnection::Protocol protocol)
    {
        // `ws` ends with this function, the outbox's thread may not have: it looks here first.
        struct Socket
        {
            std::mutex mutex;
            std::condition_variable gone;
            httplib::ws::WebSocket* ws;
        };
        auto socket = std::make_shared<Socket>();
        socket->ws = &ws;

        Outbox::Transport transport;
        transport.send = [socket, connection = HttpServer::connection()](const std::string& data, bool binary) {
            std::lock_guard<std::mutex> lock(socket->mutex);
            if (!socket->ws) return;
            const bool sent = binary ? socket->ws->send(data.data(), data.size()) : socket->ws->send(data);
            if (sent) return;
            // Half a message may be out: nothing that followed would make sense to the client.
            socket->ws = nullptr;
            connection->end();
        };
        transport.buffered = [] { return std::size_t(0); }; // send() returns once it is sent
        transport.close = [socket, connection = HttpServer::connection()](int code, const std::string& reason) {
            std::unique_lock<std::mutex> lock(socket->mutex);
            if (!socket->ws) return;
            sendClose(*socket->ws, code, reason);
            // the client answers with a Close of its own, which ends the loop below
            if (!socket->gone.wait_for(lock, kCloseAnswerTime, [&] { return !socket->ws; })) connection->end();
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
        {
            std::lock_guard<std::mutex> lock(socket->mutex);
            socket->ws = nullptr;
        }
        socket->gone.notify_all();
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
            if (m_options.notebookPage) return res.set_redirect(m_options.publicBase + "notebook/");
            if (m_options.apps)
            {
                std::string links;
                for (const std::string& name : m_options.apps->names()) links += "<li><a href=\"apps/" + name + "/\">" + escapeHtml(name) + "</a></li>";
                return sendPage(res, 200, "<h1>Apps</h1>" + (links.empty() ? "<p>There are no apps yet.</p>" : "<ul>" + links + "</ul>"));
            }
            sendPage(res, 200, "<h1>Themisto</h1><p>The kernel supervisor is running, with " + std::to_string(m_registry.sessions().size()) +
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
                    body = adrastea::parseJson(req.body);
                }
            }
            catch (const std::exception&)
            {
                sendJson(res, 400, { { "error", "invalid JSON body" } });
                return;
            }

            SessionOptions options = sessionOptionsFrom(body);
            options.owner = nameOf(req);
            std::string error;
            std::string id = m_registry.createSession(options, error, req.is_connection_closed);
            if (id.empty())
            {
                sendJson(res, SessionRegistry::isLimit(error) ? 429 : 500, { { "error", error } });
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
                    body = adrastea::parseJson(req.body);
                }
                catch (const std::exception&)
                {
                    sendJson(res, 400, { { "error", "invalid JSON body" } });
                    return;
                }
                if (!body.empty()) newOptions = sessionOptionsFrom(body);
            }

            std::string error;
            std::string id = m_registry.restartSession(req.matches[1], error, newOptions);
            if (id.empty())
            {
                sendJson(res, error == "session not found" ? 404 : 500, { { "error", error } });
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
                const json args = req.body.empty() ? json::object() : adrastea::parseJson(req.body);
                return prepare(m_registry, askOf(req, "r", { { "method", req.matches[2].str() }, { "args", args } }))();
            });
        });

        // A Shiny app from a directory: answered once it takes connections. The session is busy with it from then on.
        m_server.Post(m_route + R"(sessions/([^/]+)/shiny)", [this](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] { return prepare(m_registry, askOf(req, "shiny", adrastea::parseJson(req.body)))(); });
        });
    }

    // Code run with nothing but HTTP (jobs.hpp): POST .../execute answers with what came of it, POST .../jobs at once.
    void HttpApi::mountJobs()
    {
        const auto jobsOf = [this](const httplib::Request& req) {
            auto session = m_registry.getSession(req.matches[1]);
            if (!session || !session->jobs) throw CallError(404, "session not found");
            return session->jobs;
        };
        const auto text = [](const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); };
        // {"code", "id"?, "stream"?, and the options of an "execute" frame}
        const auto bodyOf = [](const httplib::Request& req) {
            json body = adrastea::parseJson(req.body, false);
            if (!body.is_object()) throw CallError(400, "invalid JSON body");
            if (!body.contains("code") || !body["code"].is_string()) throw CallError(400, "code is missing");
            return body;
        };

        m_server.Post(m_route + "sessions/([^/]+)/execute", [this, jobsOf, bodyOf, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const json body = bodyOf(req);
                const bool stream = body.value("stream", false);
                const auto jobs = jobsOf(req);
                const auto job = jobs->submit(body.value("id", ""), body["code"].get<std::string>(), body);
                const auto gone = [this, closed = req.is_connection_closed] { return m_registry.stopping() || closed(); };
                if (!stream)
                {
                    // Whoever left can still ask for the job; it is not kept for one who has the answer.
                    if (!job->wait(gone)) throw CallError(503, "The request was cancelled", kCancelled);
                    std::string answer = text(job->toJson(true));
                    jobs->forget(job->id());
                    return answer;
                }
                job->follow();
                res.set_header("Cache-Control", "no-store");
                res.set_header("X-Accel-Buffering", "no");
                res.set_chunked_content_provider("application/x-ndjson", [job, jobs, gone, text](std::size_t, httplib::DataSink& sink) {
                    auto spoke = std::chrono::steady_clock::now();
                    const auto write = [&](const std::string& line) {
                        spoke = std::chrono::steady_clock::now();
                        return sink.write(line.data(), line.size());
                    };
                    if (!write(text({ { "type", "started" }, { "id", job->id() } }) + "\n")) return false;
                    for (;;)
                    {
                        const bool ended = job->ended(); // (looked at first: then nothing comes after what there is)
                        if (auto output = job->next())
                        {
                            if (!write(text({ { "type", "output" }, { "output", std::move(*output) } }) + "\n")) return false;
                            continue;
                        }
                        if (ended) break;
                        if (gone()) return false;
                        if (std::chrono::steady_clock::now() - spoke > std::chrono::seconds(15) && !write("\n")) return false;
                    }
                    json result = job->toJson(false);
                    result["type"] = "result";
                    if (write(text(result) + "\n")) jobs->forget(job->id());
                    sink.done();
                    return true;
                });
                return std::string();
            });
        });

        m_server.Post(m_route + "sessions/([^/]+)/jobs", [jobsOf, bodyOf, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const json body = bodyOf(req);
                const auto job = jobsOf(req)->submit(body.value("id", ""), body["code"].get<std::string>(), body);
                res.status = 202;
                return text(job->toJson(false));
            });
        });
        m_server.Get(m_route + "sessions/([^/]+)/jobs", [jobsOf, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] { return text({ { "jobs", jobsOf(req)->list() } }); });
        });
        // `wait` (ms): answered once the job has ended, or that long after
        m_server.Get(m_route + "sessions/([^/]+)/jobs/([^/]+)", [this, jobsOf, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const auto job = jobsOf(req)->find(req.matches[2]);
                if (!job) throw CallError(404, "job not found");
                if (req.has_param("wait"))
                {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::stoll(req.get_param_value("wait")));
                    job->wait([&] { return std::chrono::steady_clock::now() >= until || m_registry.stopping() || req.is_connection_closed(); });
                }
                return text(job->toJson(true));
            });
        });
        // One that is over is forgotten; another is cancelled, and stays to be asked about.
        m_server.Delete(m_route + "sessions/([^/]+)/jobs/([^/]+)", [jobsOf, text](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const auto jobs = jobsOf(req);
                const auto job = jobs->find(req.matches[2]);
                if (!job) throw CallError(404, "job not found");
                const bool cancelled = jobs->cancel(job->id());
                if (!cancelled && job->ended()) jobs->forget(job->id());
                return text({ { "id", job->id() }, { "cancelled", cancelled } });
            });
        });
    }

    // The histories on disk (--history-dir), those of sessions long gone among them.
    void HttpApi::mountHistory()
    {
        const auto store = [this] {
            if (!m_registry.historyStore()) throw CallError(404, "histories are not kept (see --history-dir)");
            return m_registry.historyStore();
        };
        m_server.Get(m_route + "history", [this, store](const httplib::Request&, httplib::Response& res) {
            sendAnswer(res, [&] {
                json sessions = store()->list();
                for (json& session : sessions) session["running"] = m_registry.getSession(session["sessionId"].get<std::string>()) != nullptr;
                return json{ { "sessions", sessions } }.dump(-1, ' ', false, json::error_handler_t::replace);
            });
        });
        m_server.Get(m_route + "history/([^/]+)", [store](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                auto history = store()->read(req.matches[1]);
                if (!history) throw CallError(404, "there is no history of that session");
                return *history;
            });
        });
        m_server.Delete(m_route + "history/([^/]+)", [this, store](const httplib::Request& req, httplib::Response& res) {
            sendAnswer(res, [&] {
                const auto histories = store();
                if (m_registry.getSession(req.matches[1])) throw CallError(409, "the session is still running");
                if (!histories->remove(req.matches[1])) throw CallError(404, "there is no history of that session");
                return json{ { "sessionId", req.matches[1].str() }, { "status", "removed" } }.dump();
            });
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
                json request = adrastea::parseJson(req.body, false);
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
