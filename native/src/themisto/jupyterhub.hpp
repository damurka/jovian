#ifndef THEMISTO_JUPYTERHUB_HPP
#define THEMISTO_JUPYTERHUB_HPP

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "adrastea/json.hpp"

#include "auth.hpp"

namespace themisto
{
    // Themisto as a JupyterHub user's server (Spawner.cmd): who may use it is
    // the hub's to say, and the hub is told when it was last used, so that it
    // can stop idle servers.
    class JupyterHub : public Authenticator
    {
    public:
        // What the hub passes its servers, in JUPYTERHUB_* environment variables.
        struct Settings
        {
            std::string apiToken;          // _API_TOKEN: this server's own
            std::string apiUrl;            // _API_URL: "http://127.0.0.1:8081/hub/api"
            std::string activityUrl;       // _ACTIVITY_URL
            std::string clientId;          // _CLIENT_ID
            std::string callbackUrl;       // _OAUTH_CALLBACK_URL: "/user/ada/oauth_callback"
            std::string hubHost;           // _HOST: the hub's address for browsers, when it is another than this server's
            std::string hubBaseUrl = "/";  // _BASE_URL
            std::string servicePrefix;     // _SERVICE_PREFIX: "/user/ada/"
            std::string serviceUrl;        // _SERVICE_URL: "http://127.0.0.1:51234/user/ada/", where to listen
            std::string serverName;        // _SERVER_NAME: "" for the user's default server
            std::chrono::seconds activityInterval{ 300 }; // _ACTIVITY_INTERVAL: how often to report; not set by the hub itself
            // _OAUTH_ACCESS_SCOPES: any of these lets a user in
            std::vector<std::string> accessScopes;
        };
        // Throws std::runtime_error naming the variable that is missing.
        static Settings settingsFromEnvironment();

        // The cookie that says which login at the hub a browser's requests belong to; every server of the hub's gets it.
        static constexpr const char* kSessionCookie = "jupyterhub-session-id";

        explicit JupyterHub(Settings settings);

        const Settings& settings() const { return m_settings; }

        // The hub's version, which a server says it works with (else the hub warns that it is too old); "" when the hub
        // could not be asked. Asked for once, before anything is served.
        void askVersion();
        const std::string& version() const { return m_version; }

        // Asks the hub whose token it is and whether they may use this server; an answer is kept for five minutes.
        std::optional<Identity> fromToken(const std::string& token) override;

        // The hub's page that logs a browser in and sends it back to callbackUrl with `state` and a code ...
        std::string loginUrl(const std::string& state) const;
        // ... which this exchanges for the user's token; nothing when the hub refuses it.
        std::optional<std::string> tokenForCode(const std::string& code) const;

        // Tells the hub; false when it could not be reached or refused.
        bool reportActivity(std::chrono::system_clock::time_point lastActivity) const;

        // Whether a user model (GET /user) holds one of `required`.
        static bool allowed(const adrastea::json& user, const std::vector<std::string>& required);

    private:
        struct Answer
        {
            std::optional<Identity> identity;
            std::chrono::steady_clock::time_point expires;
        };

        const Settings m_settings;
        std::string m_version;
        std::mutex m_mutex;
        std::map<std::string, Answer> m_answers;
    };
}

#endif
