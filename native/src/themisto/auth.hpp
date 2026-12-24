#ifndef THEMISTO_AUTH_HPP
#define THEMISTO_AUTH_HPP

#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace themisto
{
    // Whoever a request comes from. Every one who gets in has the same rights
    // -- all of them: a session runs any code -- so this is only a name.
    struct Identity
    {
        std::string name;
    };

    // A way of telling who may use the supervisor. Any number can be set up;
    // a request is let in by the first that knows it. Called from the
    // server's threads, several at a time.
    class Authenticator
    {
    public:
        virtual ~Authenticator() = default;

        // A token sent with the request (an Authorization header, ?token=).
        virtual std::optional<Identity> fromToken(const std::string& token) = 0;
        // What a person typed on the login page.
        virtual std::optional<Identity> fromLogin(const std::string& secret) { return fromToken(secret); }
    };

    // The supervisor's own token.
    class TokenAuthenticator : public Authenticator
    {
    public:
        explicit TokenAuthenticator(std::string token) : m_token(std::move(token)) {}
        std::optional<Identity> fromToken(const std::string& token) override;

    private:
        const std::string m_token;
    };

    // A password, known only by its hash. For the login page: not taken as a token.
    class PasswordAuthenticator : public Authenticator
    {
    public:
        // Throws std::invalid_argument when `hash` is not one hashPassword() made.
        explicit PasswordAuthenticator(std::string hash);
        std::optional<Identity> fromToken(const std::string&) override { return std::nullopt; }
        std::optional<Identity> fromLogin(const std::string& password) override;

    private:
        const std::string m_hash;
    };

    // "scrypt$16384$8$1$<salt>$<hash>", a new salt each time.
    std::string hashPassword(const std::string& password);
    // False too when `hash` is malformed.
    bool passwordMatches(const std::string& password, const std::string& hash);

    // Which web pages may talk to the supervisor, by the Origin header their
    // browser sends. None unless allowed: a page the user merely visits can
    // reach a local address too.
    class OriginPolicy
    {
    public:
        OriginPolicy() = default;
        // "https://app.example.com" ...; "self" for pages this server's own
        // address serves; "*" for any (which then need the token: a login's cookie is not taken from them).
        explicit OriginPolicy(std::vector<std::string> allowed);

        bool any() const { return !m_allowed.empty(); }
        bool allows(const std::string& origin, const std::string& host) const;
        // Whether a login's cookie counts in a request from there: only a page named, or this server's own.
        bool trusts(const std::string& origin, const std::string& host) const;
        // Whether `origin` is the address the request was sent to (its Host header).
        static bool same(const std::string& origin, const std::string& host);

    private:
        std::vector<std::string> m_allowed;
    };

    // The browsers that have logged in: each holds a random cookie.
    class LoginSessions
    {
    public:
        struct Login
        {
            Identity identity;
            // JupyterHub's token for this user, asked about again as time goes; empty for our own logins.
            std::string hubToken;
            // The browser's login at the hub it came with: logging out there, which ends that one, ends this one too.
            std::string hubSession;
        };
        static constexpr std::chrono::hours kLifetime{ 12 };

        // The new cookie's value.
        std::string add(Login login);
        std::optional<Login> find(const std::string& cookie);
        void remove(const std::string& cookie);

    private:
        struct Entry
        {
            Login login;
            std::chrono::steady_clock::time_point expires;
        };
        std::mutex m_mutex;
        std::map<std::string, Entry> m_logins;
    };

    // Slows down guessing passwords: after kMaxFailures wrong ones within a
    // minute from one address, none is looked at until the minute is over.
    class LoginLimiter
    {
    public:
        using Clock = std::chrono::steady_clock;
        static constexpr std::size_t kMaxFailures = 10;

        bool blocked(const std::string& address, Clock::time_point now = Clock::now());
        void failed(const std::string& address, Clock::time_point now = Clock::now());

    private:
        void prune(Clock::time_point now);
        std::mutex m_mutex;
        std::map<std::string, std::deque<Clock::time_point>> m_failures;
    };

    // The value of `name` in a Cookie header.
    std::optional<std::string> cookieValue(const std::string& header, const std::string& name);
    // A path as it is written in an address: "/a b/" is "/a%20b/".
    std::string escapePath(const std::string& path);

    // Where to go after a login: `next` if it is a path under `base`, else `base` -- never another site. Both as they are
    // written in an address.
    std::string localRedirect(const std::string& next, const std::string& base);
    std::string percentEncode(const std::string& text);
    std::string percentDecode(const std::string& text);
}

#endif
