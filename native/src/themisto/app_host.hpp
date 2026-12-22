#ifndef THEMISTO_APP_HOST_HPP
#define THEMISTO_APP_HOST_HPP

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "session_registry.hpp"

namespace themisto
{
    // What to serve as an app, from its JSON:
    //   appDir                the folder of its app.R (or server.R and ui.R)
    //   env                   {name: value} for the app's processes
    //   processes             how many may run at once (1), and
    //   minProcesses          how many do even when nobody visits (0)
    //   connectionsPerProcess how many visitors a process gets before another is started, if it may be (20)
    //   idleMinutes           when a process nobody visits ends (10); 0: never
    //   startSeconds          how long it may take to start (60)
    //   public                whether visitors need not log in (false)
    // and the options of a session: rHome, rLibs, workingDirectory (else appDir), limits ...
    struct AppDefinition
    {
        json source;
        std::string appDir;
        SessionOptions session;
        std::size_t processes = 1;
        std::size_t minProcesses = 0;
        std::size_t connectionsPerProcess = 20;
        std::chrono::milliseconds idle{ std::chrono::minutes(10) };
        std::chrono::seconds start{ 60 };
        bool isPublic = false;

        // `folder`: what a relative appDir is in. Throws std::invalid_argument.
        static AppDefinition from(const json& source, const std::filesystem::path& folder);
    };

    // The Shiny apps served to visitors (--apps). Each runs in R processes of its own, sessions like any other (listed,
    // with the app's log as their history), which are started when somebody visits, more of them when they are full,
    // started again when they end under their visitors, and stopped when nobody is left.
    class AppHost
    {
    public:
        // `path`: a folder whose subfolders are the apps, those added or removed later too (or which is one app
        // itself); a JSON file, {"<name>": {...}}; or "" for none yet. Throws when it is none of these.
        AppHost(SessionRegistry& registry, const std::string& path);
        ~AppHost();
        // From here on processes are started. The registry must be stopped before this goes.
        void start();

        // ---- for whoever runs the server ----
        json list();
        json about(const std::string& name); // throws CallError 404
        // Adds it, or replaces it, its processes then started anew.
        void put(const std::string& name, const json& source);
        bool remove(const std::string& name);
        // Its processes end, and new ones start as they are needed: it has changed on disk, say. (A file restart.txt in
        // the app's folder that is touched does the same.)
        bool restart(const std::string& name);

        // ---- for visitors ----
        std::optional<bool> isPublic(const std::string& name); // none: there is no such app
        std::vector<std::string> names();

        // One request, or one WebSocket, at a process of the app. The process isn't stopped for being idle meanwhile.
        struct Process;
        class Visit
        {
        public:
            Visit(AppHost& host, std::shared_ptr<Process> process, bool connection) : m_host(host), m_process(std::move(process)), m_connection(connection) {}
            ~Visit();
            int port() const;
            // Which process it is: the next request of the same visitor has to name it.
            const std::string& processId() const;
            // The app ended the connection, not the visitor: should its process turn out to have ended, somebody was there.
            void appLeft();

        private:
            AppHost& m_host;
            const std::shared_ptr<Process> m_process;
            const bool m_connection;
        };
        // At the process the visitor was at before, if it is still there; else at the one with the fewest, once there is
        // one. Throws CallError: 404, or 503 when the app can't be started now.
        std::shared_ptr<Visit> visit(const std::string& name, const std::string& processId, bool connection, const std::function<bool()>& cancelled);

        static bool validName(const std::string& name);

    private:
        using Clock = std::chrono::steady_clock;
        struct App
        {
            AppDefinition definition;
            std::vector<std::shared_ptr<Process>> processes;
            // Since it last ran well: the next start waits longer after each.
            int failures = 0;
            Clock::time_point notBefore = Clock::now();
            json lastEnd; // {"at", "error", "log"}
            bool wanted = false; // there were visitors when it ended
            bool fromFolder = false;
            std::filesystem::file_time_type restartFile{};
        };

        void readFolder();
        App* find(const std::string& name);
        json describe(const std::string& name, const App& app) const;
        // Under the lock. The rest of it happens on a thread of its own.
        void startProcess(const std::string& name, App& app);
        void run(const std::string& name, const AppDefinition& definition, const std::shared_ptr<Process>& process);
        void retire(App& app, bool startAgain);
        void stopProcess(const std::shared_ptr<Process>& process);
        void failed(App& app);
        void keep();
        // What an app's session said last, and why it ended.
        json lastWords(const std::string& sessionId, const std::string& error);

        SessionRegistry& m_registry;
        std::filesystem::path m_folder; // of apps; none: empty
        std::string m_onlyApp;          // the name of the one app that m_folder is

        std::mutex m_mutex;
        std::condition_variable m_changed;
        std::map<std::string, App> m_apps;
        bool m_stopping = false;
        std::thread m_keeper;
    };
}

#endif
