#ifndef THEMISTO_INSTALLS_HPP
#define THEMISTO_INSTALLS_HPP

#include <functional>
#include <string>
#include <vector>

#include "kernel_calls.hpp"
#include "library_use.hpp"

namespace themisto
{
    // What installing R packages (r_packages.hpp) and Python packages (python_packages.hpp) have in common.

    // Where an install says how it goes. All called on the install's own thread.
    struct InstallReport
    {
        // A line for a log.
        std::function<void(const std::string&)> output = [](const std::string&) {};
        // How far it has got, for people: {phase, done, total, current, bytes}.
        std::function<void(const json&)> progress = [](const json&) {};
        // Asked several times a second: whether nobody waits for it any more. It then gives up while it is waiting for
        // something; an install that is replacing packages is finished.
        std::function<bool()> cancelled = [] { return false; };
    };

    // The names of errors a client tells apart (CallError::name).
    inline constexpr const char* kPackagesInUse = "PackagesInUse";
    inline constexpr const char* kRPackagesOffline = "RPackagesOffline";
    inline constexpr const char* kPythonPackagesOffline = "PythonPackagesOffline";

    // The sessions a library is shared with.
    struct LibrarySessions
    {
        LibraryUse& use;
        // The sessions on a library (its key) that have any of `packages` loaded, or may have: their ids.
        std::function<std::vector<std::string>(const std::string& library, const std::vector<std::string>& packages)> usingIt;
    };
    LibrarySessions rSessions(SessionRegistry& registry);
    LibrarySessions pythonSessions(SessionRegistry& registry);

    // Holds a library, once no session uses `packages` of it. When some do: waits for them to end, having called
    // onWait(their number) once, or with `defer` throws kPackagesInUse.
    LibraryUse::Lease holdWhenUnused(const LibrarySessions& sessions, const std::string& library, const std::vector<std::string>& packages,
                                     bool defer, const InstallReport& report, const std::function<void(std::size_t)>& onWait);

    // "1 session", "2 sessions"; "a, b".
    std::string sessionCount(std::size_t count);
    std::string listed(const std::vector<std::string>& names);
    std::string trimmed(const std::string& text);
    // Lines kept for an error that comes without a reason: the last few hundred.
    void keepLine(std::vector<std::string>& lines, const std::string& line);
    // The last five of them, on one line.
    std::string lastLines(const std::vector<std::string>& lines, std::size_t from = 0);
    // Waits this long; throws kCancelled when it is.
    void pause(std::chrono::milliseconds time, const InstallReport& report);
}

#endif
