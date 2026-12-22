#ifndef THEMISTO_SESSION_ASKS_HPP
#define THEMISTO_SESSION_ASKS_HPP

#include <functional>
#include <optional>
#include <string>

#include "kernel_calls.hpp"
#include "session_registry.hpp"

namespace themisto
{
    // What can be asked of a session besides running code, the same over HTTP and in an "ask" frame:
    //   variables                      -- its variables, or Stata's dataset
    //   table {name, start, count}     -- a page of rows; Stata: {start, count, variables, formatted}
    //   r {method, args}               -- a method of hera's
    //   loaded-packages                -- {"packages": [...] or null}
    //   history                        -- what it ran, and what came of it (ExecutionHistory)
    //   shiny {appDir, host, port, launchBrowser, readyTimeout, env} -- {"host", "port", "url"}, once the app listens
    struct Ask
    {
        std::string sessionId;
        std::string what;
        json args = json::object();
        // For Shiny: the id of the execution that the app is, whose end is told as any other's.
        std::string id;
        SessionHub::SubscriberId client = 0;
        std::optional<long long> timeoutMs = {};
        std::function<bool()> cancelled = {};
    };

    // Takes its place among the session's cells now, and gives what answers it: JSON text, or a CallError. To be
    // called on a thread that may wait. Throws CallError itself when it can't be asked at all.
    std::function<std::string()> prepare(SessionRegistry& registry, Ask ask);
}

#endif
