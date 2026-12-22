#include "jupyterhub.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

#include <httplib.h>

#include "iso_time.hpp"

namespace themisto
{
    using adrastea::json;

    namespace
    {
        constexpr std::chrono::minutes kAnswerLifetime{ 5 };
        // A refusal is asked about again sooner: the user may just have been given access.
        constexpr std::chrono::seconds kRefusalLifetime{ 10 };

        std::string env(const char* name, const char* fallback = nullptr)
        {
            if (const char* value = std::getenv(name)) return value;
            if (fallback) return fallback;
            throw std::runtime_error(std::string("--jupyterhub needs ") + name + ", which JupyterHub sets for the servers it starts");
        }

        struct Url
        {
            std::string origin; // "http://127.0.0.1:8081"
            std::string path;   // "/hub/api"
        };

        Url splitUrl(const std::string& url)
        {
            if (!url.starts_with("http://"))
            {
                throw std::runtime_error("JupyterHub's internal address must be an http:// one (internal_ssl is not supported): " + url);
            }
            const std::size_t slash = url.find('/', 7);
            return { url.substr(0, slash), slash == std::string::npos ? "" : url.substr(slash) };
        }

        // For the log: why a request failed.
        std::string outcome(const httplib::Result& response)
        {
            return response ? "status " + std::to_string(response->status) : httplib::to_string(response.error());
        }

        httplib::Client clientFor(const Url& url)
        {
            httplib::Client client(url.origin);
            client.set_connection_timeout(10);
            client.set_read_timeout(20);
            return client;
        }
    }

    JupyterHub::Settings JupyterHub::settingsFromEnvironment()
    {
        Settings settings;
        settings.apiToken = env("JUPYTERHUB_API_TOKEN");
        settings.apiUrl = env("JUPYTERHUB_API_URL");
        settings.servicePrefix = env("JUPYTERHUB_SERVICE_PREFIX");
        settings.clientId = env("JUPYTERHUB_CLIENT_ID");
        settings.serviceUrl = env("JUPYTERHUB_SERVICE_URL", "");
        settings.activityUrl = env("JUPYTERHUB_ACTIVITY_URL", "");
        settings.callbackUrl = env("JUPYTERHUB_OAUTH_CALLBACK_URL", (settings.servicePrefix + "oauth_callback").c_str());
        settings.hubHost = env("JUPYTERHUB_HOST", "");
        settings.hubBaseUrl = env("JUPYTERHUB_BASE_URL", "/");
        settings.serverName = env("JUPYTERHUB_SERVER_NAME", "");
        if (const long seconds = std::atol(env("JUPYTERHUB_ACTIVITY_INTERVAL", "300").c_str()); seconds > 0)
        {
            settings.activityInterval = std::chrono::seconds(seconds);
        }
        const json scopes = json::parse(env("JUPYTERHUB_OAUTH_ACCESS_SCOPES", "[]"), nullptr, false);
        if (scopes.is_array())
        {
            for (const json& scope : scopes)
            {
                if (scope.is_string()) settings.accessScopes.push_back(scope.get<std::string>());
            }
        }
        if (settings.accessScopes.empty())
        {
            throw std::runtime_error("--jupyterhub needs JUPYTERHUB_OAUTH_ACCESS_SCOPES, which says who may use this server "
                                     "(JupyterHub 3 and newer set it)");
        }
        return settings;
    }

    JupyterHub::JupyterHub(Settings settings) : m_settings(std::move(settings))
    {
        splitUrl(m_settings.apiUrl); // throws now rather than at the first request
    }

    void JupyterHub::askVersion()
    {
        const Url url = splitUrl(m_settings.apiUrl);
        auto client = clientFor(url);
        client.set_connection_timeout(3);
        client.set_read_timeout(3);
        if (auto response = client.Get(url.path + "/")) m_version = response->get_header_value("X-JupyterHub-Version");
    }

    bool JupyterHub::allowed(const json& user, const std::vector<std::string>& required)
    {
        if (!user.is_object() || !user.contains("scopes") || !user["scopes"].is_array()) return false;
        for (const json& scope : user["scopes"])
        {
            if (!scope.is_string()) continue;
            const std::string held = scope.get<std::string>();
            for (const std::string& wanted : required)
            {
                // "access:servers!server=ada/" as it is, or "access:servers": every server (an admin's)
                if (held == wanted || held == wanted.substr(0, wanted.find('!'))) return true;
            }
        }
        return false;
    }

    std::optional<Identity> JupyterHub::fromToken(const std::string& token)
    {
        if (token.empty()) return std::nullopt;
        const auto now = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            std::erase_if(m_answers, [&](const auto& answer) { return answer.second.expires <= now; });
            if (auto known = m_answers.find(token); known != m_answers.end()) return known->second.identity;
        }

        const Url url = splitUrl(m_settings.apiUrl);
        auto client = clientFor(url);
        auto response = client.Get(url.path + "/user", { { "Authorization", "token " + token } });
        if (!response)
        {
            std::cerr << "[themisto] JupyterHub could not be asked who a token belongs to: " << outcome(response) << std::endl;
            return std::nullopt; // not kept: it may be back in a moment
        }

        std::optional<Identity> identity;
        if (response->status == 200)
        {
            const json user = json::parse(response->body, nullptr, false);
            if (allowed(user, m_settings.accessScopes)) identity = Identity{ user.value("name", "user") };
        }
        else if (response->status >= 500)
        {
            return std::nullopt;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        // wrong tokens are remembered too, but not without end
        if (identity || m_answers.size() < 1000)
        {
            m_answers[token] = { identity, now + (identity ? std::chrono::seconds(kAnswerLifetime) : kRefusalLifetime) };
        }
        return identity;
    }

    std::string JupyterHub::loginUrl(const std::string& state) const
    {
        return m_settings.hubHost + m_settings.hubBaseUrl + "hub/api/oauth2/authorize?client_id=" + percentEncode(m_settings.clientId) +
               "&redirect_uri=" + percentEncode(m_settings.callbackUrl) + "&response_type=code&state=" + percentEncode(state);
    }

    std::optional<std::string> JupyterHub::tokenForCode(const std::string& code) const
    {
        const Url url = splitUrl(m_settings.apiUrl);
        auto client = clientFor(url);
        auto response = client.Post(url.path + "/oauth2/token", httplib::Params{
            { "client_id", m_settings.clientId },
            { "client_secret", m_settings.apiToken },
            { "grant_type", "authorization_code" },
            { "code", code },
            { "redirect_uri", m_settings.callbackUrl }
        });
        if (!response || response->status != 200)
        {
            std::cerr << "[themisto] JupyterHub did not complete a login: " << outcome(response) << std::endl;
            return std::nullopt;
        }
        const json answer = json::parse(response->body, nullptr, false);
        if (!answer.is_object() || !answer.contains("access_token") || !answer["access_token"].is_string()) return std::nullopt;
        return answer["access_token"].get<std::string>();
    }

    bool JupyterHub::reportActivity(std::chrono::system_clock::time_point lastActivity) const
    {
        if (m_settings.activityUrl.empty()) return true;
        const Url url = splitUrl(m_settings.activityUrl);
        auto client = clientFor(url);
        const std::string time = isoTime(lastActivity);
        const json body = { { "servers", { { m_settings.serverName, { { "last_activity", time } } } } }, { "last_activity", time } };
        auto response = client.Post(url.path, { { "Authorization", "token " + m_settings.apiToken } }, body.dump(), "application/json");
        if (response && response->status < 400) return true;
        std::cerr << "[themisto] JupyterHub did not take the activity report: " << outcome(response) << std::endl;
        return false;
    }
}
