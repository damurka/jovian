#include "r_packages.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <regex>
#include <sstream>

#include "adrastea/guid.hpp"

#include "library_lock.hpp"
#include "program.hpp"

namespace themisto
{
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;

    namespace
    {
        // How long a packages session waits for the next install before it stops.
        constexpr auto kIdle = 5min;

        // A string as an R literal (JSON's escapes are a subset of R's).
        std::string literal(const std::string& value) { return json(value).dump(-1, ' ', false, json::error_handler_t::replace); }

        std::vector<std::string> split(const std::string& text, char separator)
        {
            std::vector<std::string> parts;
            std::stringstream stream(text);
            for (std::string part; std::getline(stream, part, separator);) parts.push_back(part);
            return parts;
        }

        // "a,b", or "-" for none
        std::vector<std::string> names(const std::vector<std::string>& fields, std::size_t index)
        {
            return index < fields.size() && fields[index] != "-" ? split(fields[index], ',') : std::vector<std::string>();
        }

        // What a run of .jv.pkg.ensure() said.
        struct Outcome
        {
            std::string failure;
            std::string offline;
            std::optional<json> result;
            // plan_only: the packages it would install that are installed already.
            std::vector<std::string> replacing;
            // What else it printed: R's output, for an error without a reason.
            std::vector<std::string> other;
        };

        std::optional<std::string> after(const std::string& line, const char* prefix)
        {
            return line.starts_with(prefix) ? std::optional(line.substr(std::string(prefix).size())) : std::nullopt;
        }

        // Its result, or the error it ended with.
        json resultOf(const Outcome& outcome, const std::string& package)
        {
            if (!outcome.offline.empty()) throw CallError(503, outcome.offline, kRPackagesOffline);
            if (!outcome.failure.empty()) throw CallError(500, outcome.failure);
            if (outcome.result) return *outcome.result;
            // R's error and what followed it, rather than the end of a compiler's output
            const auto error = std::find_if(outcome.other.begin(), outcome.other.end(), [](const std::string& line) {
                return line.starts_with("Error") && (line.size() == 5 || !std::isalnum(static_cast<unsigned char>(line[5])));
            });
            const std::string why = lastLines(outcome.other, error == outcome.other.end() ? 0 : static_cast<std::size_t>(error - outcome.other.begin()));
            throw CallError(500, "Installing " + package + " failed" + (why.empty() ? "" : ": " + why));
        }

        // The total size of the files in a folder; what can't be read counts as nothing.
        std::uintmax_t folderSize(const fs::path& folder)
        {
            std::uintmax_t total = 0;
            std::error_code ec;
            for (fs::directory_iterator entry(folder, ec), end; !ec && entry != end; entry.increment(ec))
            {
                std::error_code unreadable;
                const auto size = entry->is_regular_file(unreadable) ? entry->file_size(unreadable) : 0;
                if (!unreadable) total += size;
            }
            return total;
        }

        // R's own locks left by an install that stopped half way: 00LOCK (the whole library) and 00LOCK-<package>. R
        // refuses to install while they are there. Called with the library taken, so no other install owns them.
        void removeStaleRLocks(const fs::path& library)
        {
            std::vector<fs::path> locks;
            std::error_code ec;
            for (fs::directory_iterator entry(library, ec), end; !ec && entry != end; entry.increment(ec))
            {
                const std::string name = entry->path().filename().string();
                if (name == "00LOCK" || name.starts_with("00LOCK-")) locks.push_back(entry->path());
            }
            for (const fs::path& lock : locks) fs::remove_all(lock, ec);
        }

        struct TemporaryFolder
        {
            fs::path path = fs::temp_directory_path() / ("jovian-r-downloads-" + adrastea::newGuid().toString());
            TemporaryFolder() { fs::create_directories(path); }
            ~TemporaryFolder()
            {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        };
    }

    void RInstallProgress::installing(const std::string& package)
    {
        m_onStatus({ { "phase", "installing" }, { "done", std::min(m_installed.size(), m_total) }, { "total", m_total }, { "current", package } });
    }

    void RInstallProgress::line(const std::string& text, bool fromScript)
    {
        if (fromScript)
        {
            if (text.starts_with("Checking ")) m_onStatus({ { "phase", "checking" } });
            else if (text.starts_with("Installing "))
            {
                m_total = 1;
                for (std::size_t at = text.find(", "); at != std::string::npos; at = text.find(", ", at + 2)) ++m_total;
                m_onStatus({ { "phase", "downloading" }, { "done", 0 }, { "total", m_total } });
            }
            else if (text.starts_with("Some downloads did not finish"))
            {
                m_onStatus({ { "phase", "retrying" }, { "done", m_installed.size() }, { "total", m_total } });
            }
            return;
        }
        if (text.size() > 500) return;
        // R's lines saying a package is installed: a Windows binary unpacked, a source (or Linux binary) package built;
        // then those saying one is being built. (Quoted as the locale has it: ' " or the curly ones.)
        static const std::string package = "([A-Za-z][A-Za-z0-9.]*)", open = "(?:\xe2\x80\x98|'|\")", close = "(?:\xe2\x80\x99|'|\")";
        static const std::regex installed[] = { std::regex("^package " + open + package + close + " successfully unpacked"), std::regex("^\\* DONE \\(" + package + "\\)") };
        static const std::regex building[] = { std::regex("^begin installing package " + open + package + close),
                                               std::regex("^\\* installing \\*(?:source|binary)\\* package " + open + package + close) };
        std::smatch match;
        for (const std::regex& pattern : installed)
        {
            if (std::regex_search(text, match, pattern) && m_installed.insert(match[1]).second) return installing(match[1]);
        }
        for (const std::regex& pattern : building)
        {
            if (std::regex_search(text, match, pattern)) return installing(match[1]);
        }
    }

    json ensureRPackage(const RInstallHost& host, const json& request, const InstallReport& report)
    {
        const std::string name = request.value("name", "");
        std::vector<std::string> libraries = request.value("libraries", std::vector<std::string>());
        std::erase(libraries, "");
        const fs::path library = libraries.empty() ? fs::path() : fs::path(libraries.front());
        const std::string whenInUse = request.value("whenInUse", "wait");
        KernelWait wait;
        wait.timeout = std::chrono::milliseconds(request.value("timeoutMs", 30ll * 60'000));

        std::unique_ptr<LibraryLock> lock;
        if (!library.empty())
        {
            LibraryLock::Waiting waiting;
            waiting.stale = host.staleLock;
            waiting.cancelled = report.cancelled;
            waiting.onWait = [&] {
                report.output("Waiting for another process to finish installing R packages into the library");
                report.progress({ { "phase", "waiting" } });
            };
            lock = LibraryLock::take(library, waiting);
            if (!lock) throw CallError(503, "The install was cancelled", kCancelled);
            removeStaleRLocks(library);
        }
        const TemporaryFolder downloads;

        std::string repos;
        for (const std::string& repo : request.value("repos", std::vector<std::string>())) repos += (repos.empty() ? "" : ", ") + literal(repo);
        auto call = [&](bool planOnly) {
            return "base::as.environment(\"tools:jovian\")$.jv.pkg.ensure(" + literal(name) +
                ", min_version = " + literal(request.value("minVersion", "")) +
                ", update = " + (request.value("update", false) ? "TRUE" : "FALSE") +
                ", optional = " + (request.value("optional", true) ? "TRUE" : "FALSE") +
                ", repos = c(" + repos + ")" +
                ", min_r = " + literal(request.value("minRVersion", "")) +
                ", on_demand_field = " + literal(request.value("onDemandField", "")) +
                ", downloads = " + literal(downloads.path.generic_string()) +
                ", plan_only = " + (planOnly ? "TRUE" : "FALSE") + ")";
        };

        json status;
        RInstallProgress progress([&](const json& next) {
            status = next;
            report.progress(next);
        });
        auto run = [&](bool planOnly) {
            Outcome outcome;
            LineReader lines([&](const std::string& line) {
                if (auto text = after(line, "JOVIAN_PKG_ERROR: ")) outcome.failure = *text;
                else if (auto text = after(line, "JOVIAN_PKG_OFFLINE: ")) outcome.offline = *text;
                else if (auto text = after(line, "JOVIAN_PKG_PLAN: ")) outcome.replacing = names(split(*text, ' '), 1);
                else if (auto text = after(line, "JOVIAN_PKG_RESULT: "))
                {
                    const auto fields = split(*text, ' ');
                    json result = { { "installed", names(fields, 2) }, { "offline", fields.size() > 3 && fields[3] == "offline" } };
                    if (fields.size() > 0 && !fields[0].empty() && fields[0] != "NA") result["previousVersion"] = fields[0];
                    if (fields.size() > 1 && fields[1] != "NA") result["version"] = fields[1];
                    outcome.result = std::move(result);
                }
                else if (auto text = after(line, "JOVIAN_PKG: "))
                {
                    report.output(*text);
                    progress.line(*text, true);
                }
                else if (const std::string plain = trimmed(line); !plain.empty())
                {
                    progress.line(plain, false);
                    keepLine(outcome.other, plain);
                }
            });
            KernelWait running = wait;
            running.onText = [&](const std::string& text) { lines.add(text); };
            // R downloads every package at once and says nothing until all have arrived: while it does, the size of
            // what has arrived is what shows the install is moving.
            std::uintmax_t shown = 0;
            auto looked = Clock::now();
            running.onTick = [&] {
                report.cancelled(); // (it keeps the connection to the client alive)
                const std::string phase = status.is_object() ? status.value("phase", "") : "";
                if (planOnly || (phase != "downloading" && phase != "retrying") || Clock::now() - looked < 1s) return;
                looked = Clock::now();
                const auto bytes = folderSize(downloads.path);
                if (bytes == shown) return;
                shown = bytes;
                json moving = status;
                moving["bytes"] = bytes;
                report.progress(moving);
            };
            if (planOnly) running.cancelled = report.cancelled;
            const json reply = host.run(call(planOnly), running);
            lines.finish();
            if (reply.value("status", "") != "ok" && outcome.failure.empty() && outcome.offline.empty())
            {
                outcome.failure = reply.value("evalue", "the install stopped");
            }
            return outcome;
        };

        LibraryUse::Lease held; // new sessions wait from when it is, until the end
        if (!library.empty() && whenInUse != "proceed")
        {
            // What it would replace: an update of packages other sessions on the library have loaded waits for them
            const Outcome plan = run(true);
            // nothing to install, or why it can't be: the same outcome as the install itself
            if (!plan.failure.empty() || !plan.offline.empty() || plan.result) return resultOf(plan, name);
            if (!plan.replacing.empty())
            {
                const std::string key = libraryKey(library.string());
                held = holdWhenUnused(host.sessions, key, plan.replacing, whenInUse == "defer", report, [&](std::size_t users) {
                    report.output("Waiting for " + sessionCount(users) + " using " + listed(plan.replacing) + " to end before replacing " + (plan.replacing.size() == 1 ? "it" : "them"));
                    report.progress({ { "phase", "waiting" } });
                });
                // nothing of our own keeps a package to replace loaded either (the library is held: none starts again)
                host.stopHelpers(key);
            }
        }
        return resultOf(run(false), name);
    }

    // ---- RPackages ----

    RPackages::RPackages(SessionRegistry& registry) : m_registry(registry), m_keeper([this] { stopIdle(); }) {}

    RPackages::~RPackages()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_changed.notify_all();
        m_keeper.join();
    }

    void RPackages::stopIdle()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_changed.wait_for(lock, 10s, [this] { return m_stopping; }))
        {
            std::vector<std::string> idle;
            std::erase_if(m_entries, [&](const auto& item) {
                const Entry& entry = *item.second;
                if (entry.inUse > 0 || Clock::now() - entry.lastUsed < kIdle) return false;
                idle.push_back(entry.sessionId);
                return true;
            });
            lock.unlock();
            for (const std::string& id : idle)
            {
                if (!id.empty()) m_registry.stopSession(id);
            }
            lock.lock();
        }
    }

    std::string RPackages::sessionOf(Entry& entry, const std::string& rHome, const std::string& libraries)
    {
        std::lock_guard<std::mutex> lock(entry.starting);
        auto session = entry.sessionId.empty() ? nullptr : m_registry.getSession(entry.sessionId);
        if (session && session->status == SessionStatus::Ready) return entry.sessionId;
        if (session)
        {
            session.reset();
            m_registry.stopSession(entry.sessionId); // it crashed
        }
        SessionOptions options;
        options.kernelType = "r";
        options.rHome = rHome;
        options.rLibs = libraries;
        options.workingDirectory = fs::temp_directory_path().string();
        options.role = SessionRole::Packages;
        std::string error;
        entry.sessionId = m_registry.createSession(options, error);
        if (entry.sessionId.empty()) throw CallError(500, error, "KernelStart");
        return entry.sessionId;
    }

    json RPackages::ensure(const json& request, const InstallReport& report)
    {
        const std::string rHome = request.value("rHome", "");
        std::vector<std::string> libraries = request.value("libraries", std::vector<std::string>());
        std::erase(libraries, "");
        const std::string joined = joinPathList(libraries);

        std::shared_ptr<Entry> entry;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto& there = m_entries[rHome + "\n" + joined];
            if (!there) there = std::make_shared<Entry>();
            entry = there;
            ++entry->inUse; // not idle until this install is over, however long it takes
        }
        struct Release
        {
            RPackages& packages;
            Entry& entry;
            ~Release()
            {
                std::lock_guard<std::mutex> lock(packages.m_mutex);
                --entry.inUse;
                entry.lastUsed = Clock::now();
            }
        } release{ *this, *entry };

        const RInstallHost host{
            rSessions(m_registry),
            [&](const std::string& code, const KernelWait& wait) {
                return executeAndWait(m_registry, sessionOf(*entry, rHome, joined), code, json::object(), wait);
            },
            [this](const std::string& library) { m_registry.busyHelpers().stopOn(library); }
        };
        return ensureRPackage(host, request, report);
    }
}
