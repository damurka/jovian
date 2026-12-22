#ifndef THEMISTO_R_CODE_HPP
#define THEMISTO_R_CODE_HPP

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "adrastea/json.hpp"

namespace themisto
{
    // Reading R code without running it: the names it defines and the packages
    // it attaches. R's own completer only knows what exists in the session, so
    // this covers what it cannot: names defined earlier in the cell being typed
    // (not run yet), and, while a cell runs, what that cell defines and attaches
    // (see busy_helpers.hpp). It reads the code, so it can be wrong where R's
    // evaluation decides (a name assigned in a branch not taken, eval(parse()));
    // completion is the only use, where an extra suggestion is harmless.
    struct RCodeFacts
    {
        std::vector<std::string> defines;  // in order of first appearance
        std::vector<std::string> packages; // with library() or require()
    };
    RCodeFacts analyzeR(const std::string& code);

    // What an R session had attached, defined and loaded when it last finished a cell.
    struct RSessionState
    {
        std::vector<std::string> packages; // attached, from search(): "purrr", "stats"
        std::vector<std::string> globals;  // names in the global environment (at most 5000)
        // Loaded namespaces, attached or not: their DLLs are in use. None: not known.
        std::optional<std::vector<std::string>> loaded;
    };

    // The user expression an R execution carries to report its state. Elara
    // answers this key itself (sessionState() in interpreter_r.cpp) and ignores
    // the expression, which is what a kernel that doesn't know the key evaluates.
    inline constexpr const char* kRStateKey = ".jovian_state";
    inline constexpr const char* kRStateExpression = "invisible(NULL)";
    // From an execute_reply's content; none when it does not say.
    std::optional<RSessionState> stateFromReply(const adrastea::json& replyContent);

    // R code attaching `packages`, quietly, ignoring any that cannot be.
    std::string attachCode(const std::vector<std::string>& packages);

    // A complete_reply's content with those of `names` added that match what is
    // typed before `cursor` (in code points) and are not there yet.
    adrastea::json withNames(adrastea::json replyContent, const std::string& code, std::size_t cursor, const std::vector<std::string>& names);
}

#endif
