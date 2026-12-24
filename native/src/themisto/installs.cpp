#include "installs.hpp"

#include <algorithm>
#include <future>
#include <thread>

namespace themisto
{
    using namespace std::chrono_literals;

    namespace
    {
        // `uses` is asked of each session at once: an answer can take a while.
        std::vector<std::string> sessionsOn(SessionRegistry& registry, const std::string& library, const std::function<bool(const Session&)>& uses)
        {
            registry.stopWarmOn(library); // nobody's: they are in no one's way
            std::vector<std::pair<std::string, std::future<bool>>> asked;
            int starting = 0;
            for (const auto& session : registry.sessions())
            {
                if (libraryOf(session->options) != library || session->status == SessionStatus::Crashed) continue;
                if (session->status != SessionStatus::Ready) ++starting;
                else asked.emplace_back(session->id, std::async(std::launch::async, [session, &uses] { return uses(*session); }));
            }
            std::vector<std::string> ids;
            for (auto& [id, answer] : asked)
            {
                if (answer.get()) ids.push_back(id);
            }
            // One that is starting may load anything. (A restarted one is not counted by LibraryUse, a new one by both.)
            ids.insert(ids.end(), std::max(starting, registry.libraryUse().starting(library)), "a session that is starting");
            return ids;
        }
    }

    LibrarySessions rSessions(SessionRegistry& registry)
    {
        return { registry.libraryUse(), [&registry](const std::string& library, const std::vector<std::string>& packages) {
            // Asked now, of each: what a session has loaded is what can't be replaced under it (not knowing counts as yes).
            return sessionsOn(registry, library, [&](const Session& session) {
                const json loaded = loadedPackages(registry, session.id);
                return !loaded.is_array() || std::any_of(packages.begin(), packages.end(), [&](const std::string& name) {
                    return std::find(loaded.begin(), loaded.end(), json(name)) != loaded.end();
                });
            });
        } };
    }

    LibrarySessions pythonSessions(SessionRegistry& registry)
    {
        return { registry.libraryUse(), [&registry](const std::string& library, const std::vector<std::string>&) {
            return sessionsOn(registry, library, [](const Session&) { return true; });
        } };
    }

    LibraryUse::Lease holdWhenUnused(const LibrarySessions& sessions, const std::string& library, const std::vector<std::string>& packages,
                                     bool defer, const InstallReport& report, const std::function<void(std::size_t)>& onWait)
    {
        for (bool waited = false;; waited = true)
        {
            // New sessions are held off the library first, and who uses it is looked at after: a session that starts in
            // between is seen, or waits: never missed.
            auto lease = sessions.use.hold(library);
            const auto users = sessions.usingIt(library, packages);
            if (users.empty()) return lease;
            lease.reset();
            if (defer)
            {
                CallError error(409, listed(packages) + " can't be replaced while " + sessionCount(users.size()) + (users.size() == 1 ? " uses " : " use ") +
                                     (packages.size() == 1 ? "it" : "them"), kPackagesInUse);
                error.sessions = users;
                throw error;
            }
            if (!waited) onWait(users.size());
            pause(2s, report);
        }
    }

    std::string sessionCount(std::size_t count)
    {
        return std::to_string(count) + (count == 1 ? " session" : " sessions");
    }

    std::string listed(const std::vector<std::string>& names)
    {
        std::string text;
        for (const std::string& name : names) text += (text.empty() ? "" : ", ") + name;
        return text;
    }

    std::string trimmed(const std::string& text)
    {
        const std::size_t from = text.find_first_not_of(" \t\r\n\f\v");
        return from == std::string::npos ? "" : text.substr(from, text.find_last_not_of(" \t\r\n\f\v") - from + 1);
    }

    void keepLine(std::vector<std::string>& lines, const std::string& line)
    {
        lines.push_back(line);
        if (lines.size() > 400) lines.erase(lines.begin(), lines.begin() + 200);
    }

    std::string lastLines(const std::vector<std::string>& lines, std::size_t from)
    {
        std::string text;
        for (std::size_t i = lines.size() - std::min<std::size_t>(lines.size() - from, 5); i < lines.size(); ++i) text += (text.empty() ? "" : " | ") + lines[i];
        return text;
    }

    void pause(std::chrono::milliseconds time, const InstallReport& report)
    {
        for (auto waited = 0ms; waited < time; waited += 50ms)
        {
            if (report.cancelled()) throw CallError(503, "The install was cancelled", kCancelled);
            std::this_thread::sleep_for(50ms);
        }
    }
}
