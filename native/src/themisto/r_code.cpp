#include "r_code.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <string_view>

namespace themisto
{
    using adrastea::json;

    namespace
    {
        using Text = std::u32string;

        Text decode(const std::string& utf8)
        {
            Text text;
            text.reserve(utf8.size());
            for (std::size_t i = 0; i < utf8.size();)
            {
                const auto lead = static_cast<unsigned char>(utf8[i]);
                const std::size_t length = lead < 0x80 ? 1 : lead >> 5 == 6 ? 2 : lead >> 4 == 14 ? 3 : lead >> 3 == 30 ? 4 : 1;
                char32_t code = length == 1 ? lead : lead & (0x7f >> length);
                std::size_t read = 1;
                for (; read < length && i + read < utf8.size() && (utf8[i + read] & 0xc0) == 0x80; ++read)
                {
                    code = (code << 6) | (utf8[i + read] & 0x3f);
                }
                text += code;
                i += read;
            }
            return text;
        }

        std::string encode(std::u32string_view text)
        {
            std::string utf8;
            for (char32_t c : text)
            {
                if (c < 0x80) utf8 += static_cast<char>(c);
                else if (c < 0x800) (utf8 += static_cast<char>(0xc0 | (c >> 6))) += static_cast<char>(0x80 | (c & 0x3f));
                else if (c < 0x10000)
                {
                    utf8 += static_cast<char>(0xe0 | (c >> 12));
                    utf8 += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
                    utf8 += static_cast<char>(0x80 | (c & 0x3f));
                }
                else
                {
                    utf8 += static_cast<char>(0xf0 | (c >> 18));
                    utf8 += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
                    utf8 += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
                    utf8 += static_cast<char>(0x80 | (c & 0x3f));
                }
            }
            return utf8;
        }

        bool isDigit(char32_t c) { return c >= U'0' && c <= U'9'; }
        bool isLetter(char32_t c) { return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z'); }
        bool startsName(char32_t c) { return isLetter(c) || c == U'.' || c == U'_' || c >= 0xc0; }
        bool isSpace(char32_t c)
        {
            return c == U' ' || (c >= 9 && c <= 13) || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
                   c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000 || c == 0xfeff;
        }

        enum class Kind { Name, String, Operator, Open, Close, Other };

        struct Token
        {
            Kind kind = Kind::Other;
            std::string text;
            bool is(Kind k, std::string_view t) const { return kind == k && text == t; }
        };

        // R code as tokens, without comments and white space. Unfinished code ends where it ends.
        std::vector<Token> tokenize(const Text& code)
        {
            // longest first, so that "<<-" wins over "<-" and "<"
            static constexpr std::array<std::u32string_view, 31> operators = {
                U"<<-", U"->>", U":::", U"|>", U"<-", U"->", U"==", U"!=", U"<=", U">=", U"&&", U"||", U"::", U"$", U"@", U"=",
                U",", U";", U"~", U"+", U"-", U"*", U"/", U"^", U"<", U">", U"!", U"&", U"|", U":", U"?"
            };
            std::vector<Token> tokens;
            const std::size_t end = code.size();
            auto at = [&](std::size_t i) { return i < end ? code[i] : U'\0'; };
            for (std::size_t i = 0; i < end;)
            {
                const char32_t c = code[i];
                if (c == U'#')
                {
                    while (i < end && code[i] != U'\n') ++i;
                    continue;
                }
                if (isSpace(c))
                {
                    ++i;
                    continue;
                }
                // raw strings: r"(...)", R"[...]", r"---{...}---"
                if ((c == U'r' || c == U'R') && (at(i + 1) == U'"' || at(i + 1) == U'\''))
                {
                    std::size_t open = i + 2;
                    while (at(open) == U'-') ++open;
                    const char32_t bracket = at(open);
                    const char32_t close = bracket == U'(' ? U')' : bracket == U'[' ? U']' : bracket == U'{' ? U'}' : U'\0';
                    if (close)
                    {
                        const Text ending = Text(1, close) + Text(open - i - 2, U'-') + at(i + 1);
                        const std::size_t found = code.find(ending, open + 1);
                        tokens.push_back({ Kind::String, encode(std::u32string_view(code).substr(open + 1, found == Text::npos ? found : found - open - 1)) });
                        i = found == Text::npos ? end : found + ending.size();
                        continue;
                    }
                }
                if (c == U'"' || c == U'\'' || c == U'`')
                {
                    Text text;
                    for (++i; i < end && code[i] != c; ++i)
                    {
                        if (code[i] == U'\\' && i + 1 < end) ++i;
                        text += code[i];
                    }
                    ++i;
                    // a name in backticks is a name (`my var`)
                    tokens.push_back({ c == U'`' ? Kind::Name : Kind::String, encode(text) });
                    continue;
                }
                const bool number = isDigit(c) || (c == U'.' && isDigit(at(i + 1)));
                if (startsName(c) && !number)
                {
                    const std::size_t from = i;
                    while (i < end && (startsName(code[i]) || isDigit(code[i]))) ++i;
                    tokens.push_back({ Kind::Name, encode(std::u32string_view(code).substr(from, i - from)) });
                    continue;
                }
                if (number)
                {
                    while (i < end && (isDigit(code[i]) || isLetter(code[i]) || code[i] == U'.' || code[i] == U'_')) ++i;
                    tokens.push_back({ Kind::Other, "0" });
                    continue;
                }
                if (c == U'(' || c == U'[' || c == U'{' || c == U')' || c == U']' || c == U'}')
                {
                    tokens.push_back({ c == U'(' || c == U'[' || c == U'{' ? Kind::Open : Kind::Close, encode({ &c, 1 }) });
                    ++i;
                    continue;
                }
                const auto rest = std::u32string_view(code).substr(i);
                const auto op = std::find_if(operators.begin(), operators.end(), [&](auto o) { return rest.starts_with(o); });
                tokens.push_back({ op != operators.end() ? Kind::Operator : Kind::Other, encode(op != operators.end() ? *op : rest.substr(0, 1)) });
                i += op != operators.end() ? op->size() : 1;
            }
            return tokens;
        }

        void addOnce(std::vector<std::string>& list, const std::string& value)
        {
            if (std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
        }

        bool isPackageName(const std::string& text)
        {
            return !text.empty() && isLetter(static_cast<unsigned char>(text[0])) &&
                   std::all_of(text.begin(), text.end(), [](unsigned char c) { return isLetter(c) || isDigit(c) || c == '.'; });
        }

        // `...` and `..1`: a function's dots, not names to complete.
        bool isDots(const std::string& name)
        {
            return name == "..." || (name.size() > 2 && name.starts_with("..") &&
                                     std::all_of(name.begin() + 2, name.end(), [](unsigned char c) { return isDigit(c); }));
        }

        std::vector<std::string> strings(const json& value)
        {
            std::vector<std::string> result;
            if (value.is_array())
            {
                for (const json& item : value) if (item.is_string()) result.push_back(item.get<std::string>());
            }
            return result;
        }
    }

    RCodeFacts analyzeR(const std::string& code)
    {
        static const std::set<std::string> reserved = {
            "if", "else", "repeat", "while", "function", "for", "in", "next", "break",
            "TRUE", "FALSE", "NULL", "Inf", "NaN", "NA", "NA_integer_", "NA_real_", "NA_character_", "NA_complex_"
        };
        static const Token none;
        const std::vector<Token> tokens = tokenize(decode(code));
        auto at = [&](std::size_t i) -> const Token& { return i < tokens.size() ? tokens[i] : none; };

        RCodeFacts facts;
        auto define = [&](const std::string& name) {
            if (!name.empty() && !reserved.contains(name) && !isDots(name)) addOnce(facts.defines, name);
        };

        // The brackets open here: `=` assigns only outside ( and [, inside which it names an argument; braces are blocks.
        std::vector<char> open;
        for (std::size_t i = 0; i < tokens.size(); ++i)
        {
            const Token& token = tokens[i];
            const Token& next = at(i + 1);
            const Token& previous = i > 0 ? tokens[i - 1] : none;
            const bool inCall = std::any_of(open.begin(), open.end(), [](char bracket) { return bracket != '{'; });

            if (token.kind == Kind::Open) open.push_back(token.text[0]);
            else if (token.kind == Kind::Close && !open.empty()) open.pop_back();

            if (token.kind == Kind::Name || token.kind == Kind::String)
            {
                // x <- ...   x <<- ...   x = ... (not an argument)   "x" <- ...
                const bool target = next.is(Kind::Operator, "<-") || next.is(Kind::Operator, "<<-") || (next.is(Kind::Operator, "=") && !inCall);
                // not the b of a$b <- ..., a@b <- ... or pkg::b <- ...
                const bool member = previous.kind == Kind::Operator &&
                    (previous.text == "$" || previous.text == "@" || previous.text == "::" || previous.text == ":::");
                if (target && !member) define(token.text);
            }
            // ... -> x   ... ->> x
            if ((token.is(Kind::Operator, "->") || token.is(Kind::Operator, "->>")) && next.kind == Kind::Name) define(next.text);
            if (token.kind != Kind::Name || !next.is(Kind::Open, "(")) continue;

            const Token& argument = at(i + 2);
            if (token.text == "function")
            {
                // function(a, b = 1, ...)
                int depth = 0;
                for (std::size_t j = i + 1; j < tokens.size(); ++j)
                {
                    if (tokens[j].kind == Kind::Open) ++depth;
                    else if (tokens[j].kind == Kind::Close && --depth == 0) break;
                    else if (depth == 1 && tokens[j].kind == Kind::Name && (tokens[j - 1].text == "(" || tokens[j - 1].text == ",")) define(tokens[j].text);
                }
            }
            else if (token.text == "for")
            {
                if (argument.kind == Kind::Name && at(i + 3).is(Kind::Name, "in")) define(argument.text);
            }
            else if (token.text == "assign")
            {
                if (argument.kind == Kind::String) define(argument.text);
            }
            else if ((token.text == "library" || token.text == "require") && !previous.is(Kind::Operator, "$"))
            {
                // library(pkg), library("pkg"), library(package = pkg)
                const Token& name = argument.is(Kind::Name, "package") && at(i + 3).is(Kind::Operator, "=") ? at(i + 4) : argument;
                if ((name.kind == Kind::Name || name.kind == Kind::String) && isPackageName(name.text)) addOnce(facts.packages, name.text);
            }
        }
        return facts;
    }

    std::optional<RSessionState> stateFromReply(const json& replyContent)
    {
        const json::json_pointer path("/user_expressions/" + std::string(kRStateKey));
        if (!replyContent.is_object() || !replyContent.contains(path)) return std::nullopt;
        const json& answer = replyContent.at(path);
        if (!answer.is_object() || answer.value("status", "") != "ok") return std::nullopt;
        const json data = answer.value("data", json::object());
        const json text = data.is_object() ? data.value("text/plain", json()) : json();
        const json state = text.is_string() ? json::parse(text.get<std::string>(), nullptr, false) : json();
        if (!state.is_object()) return std::nullopt;

        RSessionState result;
        static constexpr std::string_view prefix = "package:";
        for (const std::string& entry : strings(state.value("search", json())))
        {
            if (entry.starts_with(prefix)) result.packages.push_back(entry.substr(prefix.size()));
        }
        result.globals = strings(state.value("globals", json()));
        if (const json loaded = state.value("loaded", json()); loaded.is_array()) result.loaded = strings(loaded);
        return result;
    }

    std::string attachCode(const std::vector<std::string>& packages)
    {
        std::string names;
        for (const std::string& package : packages)
        {
            // a JSON string is a valid R string
            names += (names.empty() ? "" : ", ") + json(package).dump(-1, ' ', false, json::error_handler_t::replace);
        }
        return "for (.jovian_p in c(" + names + ")) "
               "try(suppressPackageStartupMessages(library(.jovian_p, character.only = TRUE)), silent = TRUE); rm(.jovian_p)";
    }

    json withNames(json replyContent, const std::string& code, std::size_t cursor, const std::vector<std::string>& names)
    {
        const std::size_t start = replyContent.value("cursor_start", cursor);
        const Text text = decode(code);
        const std::size_t from = std::min(start, text.size());
        const std::string typed = cursor > from ? encode(std::u32string_view(text).substr(from, cursor - from)) : "";

        json& matches = replyContent["matches"];
        if (!matches.is_array()) matches = json::array();
        if (!typed.empty())
        {
            std::set<std::string> there;
            for (const json& match : matches) if (match.is_string()) there.insert(match.get<std::string>());
            for (const std::string& name : names)
            {
                if (name.starts_with(typed) && there.insert(name).second) matches.push_back(name);
            }
        }
        replyContent["cursor_start"] = start;
        if (!replyContent.contains("cursor_end")) replyContent["cursor_end"] = cursor;
        return replyContent;
    }
}
