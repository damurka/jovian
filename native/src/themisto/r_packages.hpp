#ifndef THEMISTO_R_PACKAGES_HPP
#define THEMISTO_R_PACKAGES_HPP

#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "installs.hpp"

namespace themisto
{
    // Follows an install's output, the progress .jv.pkg.ensure() prints and the
    // lines install.packages() prints per package, into how far it has got.
    class RInstallProgress
    {
    public:
        explicit RInstallProgress(std::function<void(const json&)> onStatus) : m_onStatus(std::move(onStatus)) {}
        // `fromScript`: .jv.pkg.ensure()'s own (without its prefix), not R's.
        void line(const std::string& text, bool fromScript);

    private:
        void installing(const std::string& package);
        std::function<void(const json&)> m_onStatus;
        std::size_t m_total = 0;
        std::set<std::string> m_installed;
    };

    // What an install of R packages needs around it.
    struct RInstallHost
    {
        LibrarySessions sessions;
        // Runs code in the packages session and gives its execute_reply's content (kernel_calls.hpp).
        std::function<json(const std::string& code, const KernelWait& wait)> run;
        // Stops Themisto's own background R processes on a library (they have its packages loaded).
        std::function<void(const std::string& library)> stopHelpers;
        // How long another install's lock is believed without a sign of life.
        std::chrono::milliseconds staleLock{ 2 * 60'000 };
    };

    // Installs or updates an R package, and whatever of its dependency tree it
    // needs, into the first of the libraries. The work is hera's
    // .jv.pkg.ensure() (packages/hera/R/packages-ensure.R), run in a packages
    // session: an R session of its own, never a user's, which may have the very
    // packages being replaced loaded (on Windows a loaded package's DLL can't
    // be replaced). One install at a time per library, across processes
    // (library_lock.hpp). When it would replace packages that sessions on the
    // library have loaded, it waits for them, or defers, and new sessions on the
    // library wait for it.
    //
    // `request`: name, minVersion, repos (before CRAN), update (also to the
    // newest there is), optional (default true: also the suggested packages of
    // those from `repos`), libraries, minRVersion, onDemandField (a DESCRIPTION
    // field naming suggested packages to leave out), timeoutMs (30 minutes),
    // whenInUse ("wait", "defer", "proceed"). Gives {previousVersion, version,
    // installed, offline}. Throws CallError with R's explanation, or named
    // kRPackagesOffline when the repos can't be reached and what is installed
    // won't do, or kPackagesInUse when it defers.
    json ensureRPackage(const RInstallHost& host, const json& request, const InstallReport& report);

    // The packages sessions, one for each R and its libraries: they stay warm
    // between installs, so a check costs a function call, not an R start-up,
    // and stop after a few minutes without one.
    class RPackages
    {
    public:
        explicit RPackages(SessionRegistry& registry);
        ~RPackages();

        // ensureRPackage() with the R installation `request` names in rHome.
        json ensure(const json& request, const InstallReport& report);

    private:
        struct Entry
        {
            std::mutex starting;
            std::string sessionId;
            int inUse = 0;
            std::chrono::steady_clock::time_point lastUsed;
        };
        // The running session's id, started if need be.
        std::string sessionOf(Entry& entry, const std::string& rHome, const std::string& libraries);
        void stopIdle();

        SessionRegistry& m_registry;
        std::mutex m_mutex;
        std::condition_variable m_changed;
        bool m_stopping = false;
        std::map<std::string, std::shared_ptr<Entry>> m_entries;
        std::thread m_keeper;
    };
}

#endif
