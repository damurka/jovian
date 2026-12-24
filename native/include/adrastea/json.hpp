#ifndef ADRASTEA_JSON_HPP
#define ADRASTEA_JSON_HPP

// Remove annoying false positive warning on GCC: json.hpp:1394:23: warning: potential null pointer dereference
// See https://github.com/nlohmann/json/issues/3525
#ifdef __GNUC__
#   pragma GCC diagnostic push
#   pragma GCC diagnostic ignored "-Wnull-dereference"
#   include <nlohmann/json.hpp>
#   pragma GCC diagnostic pop
#else
#   include <nlohmann/json.hpp>
#endif

#include <cstddef>
#include <string>
#include <string_view>

namespace adrastea {
    // Alias for convenience across the adrastea namespace
    using json = nlohmann::json;
    namespace nl = nlohmann;

    // The deepest JSON that is read. Copying a value and writing it out call themselves for every level, so a few
    // kilobytes of "[[[[" from anyone would otherwise end the program: its thread's stack is used up.
    inline constexpr std::size_t kMaxJsonDepth = 500;

    // Whether a text's arrays and objects are nested no deeper than that. (It need not be JSON.)
    inline bool isShallowJson(std::string_view text)
    {
        std::size_t depth = 0;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            const char c = text[i];
            if (c == '"')
            {
                for (++i; i < text.size() && text[i] != '"'; ++i)
                {
                    if (text[i] == '\\') ++i;
                }
            }
            else if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
            {
                // a comment, where they are allowed: a quote in it begins no string
                const std::string_view end = text[i + 1] == '/' ? "\n" : "*/";
                const std::size_t at = text.find(end, i + 2);
                if (at == std::string_view::npos) return true;
                i = at + end.size() - 1;
            }
            else if (c == '[' || c == '{')
            {
                if (++depth > kMaxJsonDepth) return false;
            }
            else if ((c == ']' || c == '}') && depth > 0) --depth;
        }
        return true;
    }

    // As dump(), which throws when a string in it is not UTF-8: such bytes become U+FFFD here.
    inline std::string toText(const json& value)
    {
        return value.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    // json::parse() for a text of someone else's: one that is nested too deeply is taken for one that is not JSON.
    inline json parseJson(std::string_view text, bool allowExceptions = true, bool ignoreComments = false)
    {
        if (isShallowJson(text)) return json::parse(text, nullptr, allowExceptions, ignoreComments);
        if (allowExceptions) throw json::parse_error::create(101, std::size_t{ 0 }, "the JSON is nested too deeply", nullptr);
        return json(json::value_t::discarded);
    }
}

#endif