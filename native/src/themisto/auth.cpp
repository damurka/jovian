#include "auth.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "access.hpp"

namespace themisto
{
    namespace
    {
        constexpr std::uint64_t kScryptN = 16384, kScryptR = 8, kScryptP = 1;
        constexpr std::uint64_t kScryptMemory = 64u << 20;
        constexpr std::size_t kSaltBytes = 16, kHashBytes = 32;
        const std::string kScryptPrefix = "scrypt$16384$8$1$";

        std::string toHex(const unsigned char* bytes, std::size_t count)
        {
            static const char* digits = "0123456789abcdef";
            std::string hex;
            for (std::size_t i = 0; i < count; ++i)
            {
                hex += digits[bytes[i] >> 4];
                hex += digits[bytes[i] & 0x0f];
            }
            return hex;
        }

        int hexValue(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        std::string scrypt(const std::string& password, const std::string& salt)
        {
            unsigned char hash[kHashBytes];
            if (EVP_PBE_scrypt(password.data(), password.size(), reinterpret_cast<const unsigned char*>(salt.data()), salt.size(),
                               kScryptN, kScryptR, kScryptP, kScryptMemory, hash, sizeof(hash)) != 1)
            {
                throw std::runtime_error("could not hash the password (EVP_PBE_scrypt failed)");
            }
            return toHex(hash, sizeof(hash));
        }

        std::string lower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // "https://Example.com:443/" -> "https://example.com"
        std::string normalOrigin(std::string origin)
        {
            origin = lower(std::move(origin));
            while (!origin.empty() && origin.back() == '/') origin.pop_back();
            for (const auto& [scheme, port] : { std::pair{ "http://", ":80" }, std::pair{ "https://", ":443" } })
            {
                if (origin.starts_with(scheme) && origin.ends_with(port)) origin.resize(origin.size() - std::string(port).size());
            }
            return origin;
        }
    }

    std::optional<Identity> TokenAuthenticator::fromToken(const std::string& token)
    {
        if (!access::tokenMatches(token, m_token)) return std::nullopt;
        return Identity{ "user" };
    }

    PasswordAuthenticator::PasswordAuthenticator(std::string hash) : m_hash(std::move(hash))
    {
        if (!m_hash.starts_with(kScryptPrefix) || m_hash.size() != kScryptPrefix.size() + 2 * kSaltBytes + 1 + 2 * kHashBytes)
        {
            throw std::invalid_argument("the password hash is not one that `themisto --hash-password` printed");
        }
    }

    std::optional<Identity> PasswordAuthenticator::fromLogin(const std::string& password)
    {
        if (!passwordMatches(password, m_hash)) return std::nullopt;
        return Identity{ "user" };
    }

    std::string hashPassword(const std::string& password)
    {
        unsigned char bytes[kSaltBytes];
        if (RAND_bytes(bytes, sizeof(bytes)) != 1) throw std::runtime_error("could not generate a salt (RAND_bytes failed)");
        const std::string salt = toHex(bytes, sizeof(bytes));
        return kScryptPrefix + salt + "$" + scrypt(password, salt);
    }

    bool passwordMatches(const std::string& password, const std::string& hash)
    {
        if (!hash.starts_with(kScryptPrefix)) return false;
        const std::size_t split = hash.find('$', kScryptPrefix.size());
        if (split == std::string::npos) return false;
        const std::string salt = hash.substr(kScryptPrefix.size(), split - kScryptPrefix.size());
        return access::tokenMatches(scrypt(password, salt), hash.substr(split + 1));
    }

    OriginPolicy::OriginPolicy(std::vector<std::string> allowed)
    {
        for (std::string& origin : allowed)
        {
            origin = normalOrigin(std::move(origin));
            if (origin.empty()) continue;
            if (origin != "self" && origin != "*" && !origin.starts_with("http://") && !origin.starts_with("https://"))
            {
                throw std::invalid_argument("'" + origin + "' is not an origin: use self, * or one like https://app.example.com");
            }
            m_allowed.push_back(std::move(origin));
        }
    }

    bool OriginPolicy::same(const std::string& origin, const std::string& host)
    {
        const std::size_t at = origin.find("://");
        if (at == std::string::npos || host.empty()) return false;
        // The scheme can't be compared: behind a proxy that does HTTPS, the page's is https and this server's http.
        return normalOrigin(origin) == normalOrigin(origin.substr(0, at + 3) + host);
    }

    bool OriginPolicy::trusts(const std::string& origin, const std::string& host) const
    {
        const std::string normal = normalOrigin(origin);
        return std::any_of(m_allowed.begin(), m_allowed.end(), [&](const std::string& allowed) {
            return allowed == "self" ? same(origin, host) : allowed != "*" && allowed == normal;
        });
    }

    bool OriginPolicy::allows(const std::string& origin, const std::string& host) const
    {
        return trusts(origin, host) || std::find(m_allowed.begin(), m_allowed.end(), "*") != m_allowed.end();
    }

    std::string LoginSessions::add(Login login)
    {
        const std::string cookie = access::newToken();
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(m_mutex);
        std::erase_if(m_logins, [&](const auto& entry) { return entry.second.expires <= now; });
        m_logins[cookie] = { std::move(login), now + kLifetime };
        return cookie;
    }

    std::optional<LoginSessions::Login> LoginSessions::find(const std::string& cookie)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto entry = m_logins.find(cookie);
        if (entry == m_logins.end() || entry->second.expires <= std::chrono::steady_clock::now()) return std::nullopt;
        return entry->second.login;
    }

    void LoginSessions::remove(const std::string& cookie)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_logins.erase(cookie);
    }

    void LoginLimiter::prune(Clock::time_point now)
    {
        for (auto& [address, times] : m_failures)
        {
            while (!times.empty() && now - times.front() >= std::chrono::minutes(1)) times.pop_front();
        }
        std::erase_if(m_failures, [](const auto& entry) { return entry.second.empty(); });
    }

    bool LoginLimiter::blocked(const std::string& address, Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        prune(now);
        auto failures = m_failures.find(address);
        return failures != m_failures.end() && failures->second.size() >= kMaxFailures;
    }

    void LoginLimiter::failed(const std::string& address, Clock::time_point now)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_failures[address].push_back(now);
    }

    std::optional<std::string> cookieValue(const std::string& header, const std::string& name)
    {
        std::stringstream stream(header);
        for (std::string pair; std::getline(stream, pair, ';');)
        {
            pair.erase(0, pair.find_first_not_of(' ') == std::string::npos ? pair.size() : pair.find_first_not_of(' '));
            if (pair.starts_with(name + "=")) return pair.substr(name.size() + 1);
        }
        return std::nullopt;
    }

    std::string localRedirect(const std::string& next, const std::string& base)
    {
        const bool plain = std::none_of(next.begin(), next.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f || c == '\\'; });
        if (!plain || !next.starts_with(base) || next.starts_with("//")) return base;
        return next;
    }

    std::string percentEncode(const std::string& text)
    {
        std::string encoded;
        for (unsigned char c : text)
        {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') encoded += static_cast<char>(c);
            else encoded += "%" + toHex(&c, 1);
        }
        return encoded;
    }

    std::string escapePath(const std::string& path)
    {
        const std::string asItIs = "/-_.~!$&'()*+,;=:@";
        std::string escaped;
        for (unsigned char c : path)
        {
            if (std::isalnum(c) || asItIs.find(static_cast<char>(c)) != std::string::npos) escaped += static_cast<char>(c);
            else escaped += "%" + toHex(&c, 1);
        }
        return escaped;
    }

    std::string percentDecode(const std::string& text)
    {
        std::string decoded;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 && hexValue(text[i + 2]) >= 0)
            {
                decoded += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
                i += 2;
            }
            else
            {
                decoded += text[i];
            }
        }
        return decoded;
    }
}
