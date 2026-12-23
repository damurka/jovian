#ifndef THEMISTO_APP_PROXY_HPP
#define THEMISTO_APP_PROXY_HPP

#include <functional>
#include <string>

#include <httplib.h>

#include "activity.hpp"
#include "app_host.hpp"

namespace themisto
{
    // Passes what visitors ask of <base>apps/<name>/... on to a process of the app, HTTP and WebSockets, and its answers
    // back. The app is served as if it were at the root: it finds out nothing of where it is but by X-Forwarded-*, and
    // what lets a visitor in here (our cookies and tokens) is not passed on to it.
    class AppProxy
    {
    public:
        struct Settings
        {
            std::string base; // "/", or "/user/ada/": as it is written in an address
            // Whether that is one of the server's own tokens.
            std::function<bool(const std::string&)> isOurToken;
            // Shows a visitor why there is no app.
            std::function<void(httplib::Response&, int status, const std::string& message)> sendError;
        };
        AppProxy(AppHost& host, Activity& activity, Settings settings) : m_host(host), m_activity(activity), m_settings(std::move(settings)) {}

        // `route`: the base, for a route's regular expression.
        void mount(httplib::Server& server, const std::string& route);

    private:
        void pass(const httplib::Request& req, httplib::Response& res, std::string body);
        void passSocket(const httplib::Request& req, httplib::ws::WebSocket& ws);
        // What of the target comes after <base>apps/<name>, without our token; "" when it does not start so.
        std::string targetFor(const httplib::Request& req, const std::string& name) const;
        httplib::Headers headersFor(const httplib::Request& req, const std::string& name) const;

        AppHost& m_host;
        Activity& m_activity;
        const Settings m_settings;
    };

    // Sends a WebSocket's Close frame without waiting for the other side's: a thread that is reading gets it.
    void sendClose(httplib::ws::WebSocket& ws, int code, const std::string& reason);
}

#endif
