#ifndef THEMISTO_HTTP_API_HPP
#define THEMISTO_HTTP_API_HPP

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <httplib.h>

#include "activity.hpp"
#include "app_host.hpp"
#include "auth.hpp"
#include "client_connection.hpp"
#include "http_server.hpp"
#include "jupyter_api.hpp"
#include "jupyterhub.hpp"
#include "r_packages.hpp"
#include "session_registry.hpp"

namespace themisto
{
    // Counts up when clients can ask for more (GET / says it): 2 has the kernel calls and the installs.
    inline constexpr int kApiVersion = 2;

    struct ServerOptions
    {
        std::string host = "127.0.0.1";
        int port = 0; // 0: a free one
        // Every path starts with it: "/", or "/user/ada/" behind a proxy that serves several.
        std::string base = "/";
        // The same as browsers have it in their address, for cookies and redirects ("/user/zo%C3%AB/"): they compare a
        // cookie's path as it is written. Worked out from `base` when empty.
        std::string publicBase;
        // Who is let in: whom any of these knows. None: everyone (--no-auth, tests only).
        std::vector<std::shared_ptr<Authenticator>> authenticators;
        // Which web pages may send requests. None: no request from a browser at all.
        OriginPolicy origins;
        // Also serve the sessions' WebSockets here, on the HTTP port.
        bool webSockets = false;
        // The Jupyter Server API, with the files under this folder.
        std::optional<std::string> jupyterRoot;
        // The notebook page's files (packages/notebook, built), served at <base>notebook/. Needs jupyterRoot.
        std::optional<std::string> notebookPage;
        // Log browsers in through JupyterHub (which is then also one of `authenticators`) instead of our own page.
        std::shared_ptr<JupyterHub> hub;
        std::size_t maxQueuedBytes = Outbox::kDefaultMaxQueued;
        // Serves these at <base>apps/<name>/. A login (its cookie) is then for them alone.
        std::shared_ptr<AppHost> apps;
    };

    class AppProxy;

    // Everything on the HTTP port: the REST surface for session lifecycle
    // (create/list/get/delete/restart), and, when the options say so, the
    // sessions' WebSockets, the Jupyter Server API and the login pages. Every
    // request passes admit() first.
    class HttpApi
    {
    public:
        HttpApi(SessionRegistry& registry, Activity& activity, ServerOptions options);

        // Called (on a server thread) when a client asks the supervisor to
        // shut down (POST /shutdown); main.cpp does the actual stopping.
        void onShutdownRequested(std::function<void()> callback) { m_onShutdown = std::move(callback); }
        ~HttpApi();

        HttpApi(const HttpApi&) = delete;
        HttpApi& operator=(const HttpApi&) = delete;

        // Binds and serves in a background thread. Returns the bound port; throws when it can't be bound.
        int start();
        void stop();

    private:
        using HandlerResponse = httplib::Server::HandlerResponse;

        // Lets a request through (Unhandled) or answers it.
        HandlerResponse admit(const httplib::Request& req, httplib::Response& res);
        std::optional<Identity> identify(const httplib::Request& req);
        std::string nameOf(const httplib::Request& req) { return identify(req).value_or(Identity{ "user" }).name; }
        bool hasLoginPage() const { return !m_options.hub && !m_options.authenticators.empty() && m_options.origins.any(); }
        bool cookieCounts(const httplib::Request& req) const;
        bool isPublicApp(const httplib::Request& req) const;
        std::string cookieName() const;
        // The Set-Cookie value; an empty `value` removes the cookie.
        std::string cookie(const httplib::Request& req, const std::string& name, const std::string& value) const;

        void mountSessions();
        void mountKernelCalls();
        void mountJobs();
        void mountHistory();
        void mountInstalls();
        void mountWebSockets();
        void mountApps();
        void mountNotebook();
        void mountLogin();
        void mountHubLogin();
        // A login's own: tabs that a browser opens again all set out at once.
        std::string stateCookie(const std::string& state) const;
        void serveWebSocket(httplib::ws::WebSocket& ws, const std::string& sessionId, ClientConnection::Protocol protocol);

        SessionRegistry& m_registry;
        Activity& m_activity;
        const ServerOptions m_options;
        const std::string m_route; // m_options.base, for a route's regular expression
        RPackages m_rPackages;
        LoginSessions m_logins;
        LoginLimiter m_limiter;
        std::unique_ptr<JupyterApi> m_jupyter;
        std::unique_ptr<AppProxy> m_appProxy;
        std::function<void()> m_onShutdown;
        int m_port = 0;
        HttpServer m_server;
        std::thread m_serverThread;
    };
}

#endif
