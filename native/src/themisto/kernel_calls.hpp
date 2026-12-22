#ifndef THEMISTO_KERNEL_CALLS_HPP
#define THEMISTO_KERNEL_CALLS_HPP

#include <chrono>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "session_registry.hpp"

namespace themisto
{
    // Why something asked of Themisto was not done: `status` is the HTTP
    // status, `name` what a client tells one failure from another by.
    struct CallError : std::runtime_error
    {
        CallError(int httpStatus, const std::string& message, std::string errorName = "Error")
            : std::runtime_error(message), status(httpStatus), name(std::move(errorName)) {}
        int status;
        std::string name;
        std::vector<std::string> sessions;
    };
    // The name of the error for something given up because the caller left or the supervisor is stopping.
    inline constexpr const char* kCancelled = "Cancelled";

    // How Themisto waits for a kernel it asked something itself.
    struct KernelWait
    {
        // Counted from when the kernel starts on the request, not while it waits behind a running cell; 0: no limit.
        std::chrono::milliseconds timeout{ 60'000 };
        // Counted from the sending instead, and the kernel left alone when it is over.
        bool fromSending = false;
        // What the code prints, for executeAndWait().
        std::function<void(const std::string&)> onText = {};
        // Called several times a second.
        std::function<void()> onTick = {};
        // Asked as often: true gives up.
        std::function<bool()> cancelled = {};
        // The request's id, which its output names; made up when empty.
        std::string id = {};
        // Not held to the session's limit on running time.
        bool unlimited = false;
    };

    // Runs code in a session and gives the execute_reply's content, once its output has arrived too. The session's
    // clients see the output, but not the reply. Throws CallError when there is none: no such session, the kernel
    // ended, the time was up (the kernel is then interrupted) or it was cancelled.
    json executeAndWait(SessionRegistry& registry, const std::string& sessionId, const std::string& code, const json& options, const KernelWait& wait);

    // A request with a plain reply (complete_request, ...), and its reply's content.
    json requestAndWait(SessionRegistry& registry, const std::string& sessionId, const std::string& type, const json& content, const KernelWait& wait);

    // A method of hera's (.jv.rpc.*) in an R session, `args` an object: its result as JSON text.
    std::string callR(SessionRegistry& registry, const std::string& sessionId, const std::string& method, const json& args, const KernelWait& wait);

    // A session's variables (R, Python), or its dataset's description (Stata), as JSON text. As it was the last time
    // (RememberedVariables), when nothing can have changed since: the kernel isn't asked then.
    std::string listVariables(SessionRegistry& registry, const std::string& sessionId, const KernelWait& wait);
    // Rows of a table in the session, `request` being {name, start, count}, or, for Stata, {start, count, variables, formatted}.
    std::string readTable(SessionRegistry& registry, const std::string& sessionId, const json& request, const KernelWait& wait);

    // The R packages a session has loaded now (their DLLs are in use), as a list; null when that can't be known: it
    // is running code (which may load anything), or doesn't say. Never interrupts it.
    json loadedPackages(SessionRegistry& registry, const std::string& sessionId, const std::function<bool()>& cancelled = {});
}

#endif
