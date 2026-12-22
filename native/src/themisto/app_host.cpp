#include "app_host.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "adrastea/guid.hpp"
#include "kernel_calls.hpp"
#include "session_asks.hpp"

namespace themisto
{
    using namespace std::chrono_literals;
    namespace fs = std::filesystem;

    namespace
    {
        // A visitor given a process by a page's request connects to it in a moment: counted as there until then.
        constexpr auto kExpected = 10s;
        // An app that ran this long ran well.
        constexpr auto kRanWell = 60s;
        constexpr std::size_t kLogBytes = 4000;

        std::int64_t nowMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        bool isAppFolder(const fs::path& folder)
        {
            std::error_code ec;
            for (const char* file : { "app.R", "server.R", "app.r", "server.r" })
            {
                if (fs::is_regular_file(folder / file, ec)) return true;
            }
            return false;
        }

        fs::file_time_type changeOf(const fs::path& file)
        {
            std::error_code ec;
            const auto time = fs::last_write_time(file, ec);
            return ec ? fs::file_time_type{} : time;
        }

        std::size_t countOf(const json& source, const char* name, long long otherwise, long long least)
        {
            const long long value = source.value(name, otherwise);
            if (value < least) throw std::invalid_argument(std::string(name) + " must be " + std::to_string(least) + " or more");
            return static_cast<std::size_t>(value);
        }
    }

    struct AppHost::Process
    {
        enum class State { Starting, Ready, Ended };
        const std::string id = adrastea::newGuid().toString();
        State state = State::Starting;
        std::string sessionId;
        int port = 0;
        std::size_t connections = 0;
        std::size_t requests = 0;
        std::deque<Clock::time_point> expected;
        Clock::time_point readySince{};
        Clock::time_point lastUsed = Clock::now();
        std::optional<Clock::time_point> leftVisitors; // when it last ended a connection itself
        const std::int64_t created = nowMs();
        bool retired = false; // to be stopped, whatever becomes of it

        std::size_t load()
        {
            while (!expected.empty() && Clock::now() - expected.front() > kExpected) expected.pop_front();
            return connections + expected.size();
        }
    };

    AppDefinition AppDefinition::from(const json& source, const fs::path& folder)
    {
        if (!source.is_object()) throw std::invalid_argument("an app is an object, {\"appDir\": ...}");
        try
        {
            AppDefinition app;
            app.source = source;
            const std::string appDir = source.value("appDir", "");
            if (appDir.empty()) throw std::invalid_argument("appDir is missing");
            app.appDir = fs::absolute(folder / appDir).lexically_normal().string();
            if (!isAppFolder(app.appDir)) throw std::invalid_argument("there is no app.R or server.R in " + app.appDir);
            app.processes = countOf(source, "processes", 1, 1);
            app.minProcesses = std::min(countOf(source, "minProcesses", 0, 0), app.processes);
            app.connectionsPerProcess = countOf(source, "connectionsPerProcess", 20, 1);
            const double idle = source.value("idleMinutes", 10.0);
            if (!(idle >= 0 && idle < 1e6)) throw std::invalid_argument("idleMinutes must be 0 or more");
            app.idle = std::chrono::milliseconds(static_cast<long long>(idle * 60'000));
            app.start = std::chrono::seconds(countOf(source, "startSeconds", 60, 1));
            app.isPublic = source.value("public", false);

            app.session = sessionOptionsFrom(source);
            if (app.session.kernelName.empty() && app.session.kernelType != "r" && app.session.kernelType != "ark")
            {
                throw std::invalid_argument("a Shiny app needs an R kernel");
            }
            // Where R reads the app's .Rprofile (renv's, say) from
            if (app.session.workingDirectory.empty()) app.session.workingDirectory = app.appDir;
            app.session.busyHelper = false;
            app.session.kernelEnv = source.value("env", std::map<std::string, std::string>());
            return app;
        }
        catch (const json::exception& e)
        {
            throw std::invalid_argument(e.what());
        }
    }

    bool AppHost::validName(const std::string& name)
    {
        return !name.empty() && name.size() <= 100 && name.front() != '.' &&
               std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_' || c == '.'; });
    }

    AppHost::AppHost(SessionRegistry& registry, const std::string& path) : m_registry(registry)
    {
        if (!path.empty())
        {
            const fs::path at = fs::absolute(path).lexically_normal();
            if (fs::is_directory(at))
            {
                m_folder = at;
                if (isAppFolder(at)) m_onlyApp = (at.has_filename() ? at : at.parent_path()).filename().string();
                if (!m_onlyApp.empty() && !validName(m_onlyApp)) m_onlyApp = "app";
                readFolder();
            }
            else
            {
                std::ifstream in(at, std::ios::binary);
                if (!in) throw std::invalid_argument("--apps is neither a folder nor a file: " + at.string());
                const json apps = json::parse(in, nullptr, false, true); // (comments are fine)
                if (!apps.is_object()) throw std::invalid_argument(at.string() + " is not a JSON object, {\"<name>\": {\"appDir\": ...}}");
                for (const auto& [name, source] : apps.items())
                {
                    if (!validName(name)) throw std::invalid_argument("\"" + name + "\" can't be an app's name: letters, digits, -, _ and . only");
                    try
                    {
                        m_apps[name].definition = AppDefinition::from(source, at.parent_path());
                    }
                    catch (const std::exception& e)
                    {
                        throw std::invalid_argument("the app \"" + name + "\": " + e.what());
                    }
                    m_apps[name].restartFile = changeOf(fs::path(m_apps[name].definition.appDir) / "restart.txt");
                }
            }
        }
    }

    void AppHost::start()
    {
        m_keeper = std::thread([this] { keep(); });
    }

    AppHost::~AppHost()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_changed.notify_all();
        if (m_keeper.joinable()) m_keeper.join();
    }

    void AppHost::readFolder()
    {
        std::map<std::string, fs::path> found;
        std::error_code ec;
        if (!m_onlyApp.empty())
        {
            if (isAppFolder(m_folder)) found[m_onlyApp] = m_folder;
        }
        else
        {
            for (const auto& entry : fs::directory_iterator(m_folder, ec))
            {
                const std::string name = entry.path().filename().string();
                if (entry.is_directory(ec) && validName(name) && isAppFolder(entry.path())) found[name] = entry.path();
            }
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        std::erase_if(m_apps, [&](auto& entry) {
            if (!entry.second.fromFolder || found.contains(entry.first)) return false;
            retire(entry.second, false);
            return true;
        });
        for (const auto& [name, folder] : found)
        {
            if (m_apps.contains(name)) continue;
            App app;
            app.definition = AppDefinition::from({ { "appDir", folder.string() } }, m_folder);
            app.fromFolder = true;
            app.restartFile = changeOf(folder / "restart.txt");
            m_apps.emplace(name, std::move(app));
        }
    }

    AppHost::App* AppHost::find(const std::string& name)
    {
        const auto found = m_apps.find(name);
        return found == m_apps.end() ? nullptr : &found->second;
    }

    // ---- for whoever runs the server ----

    json AppHost::describe(const std::string& name, const App& app) const
    {
        json processes = json::array();
        for (const auto& process : app.processes)
        {
            json one = { { "state", process->state == Process::State::Ready ? "ready" : "starting" }, { "connections", process->connections },
                         { "created", process->created } };
            if (!process->sessionId.empty()) one["sessionId"] = process->sessionId;
            if (process->port != 0) one["port"] = process->port;
            processes.push_back(std::move(one));
        }
        json about = { { "name", name }, { "path", "apps/" + name + "/" }, { "appDir", app.definition.appDir }, { "public", app.definition.isPublic },
                       { "definition", app.definition.source }, { "processes", processes } };
        if (!app.lastEnd.is_null()) about["lastEnd"] = app.lastEnd;
        return about;
    }

    json AppHost::list()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        json all = json::array();
        for (const auto& [name, app] : m_apps) all.push_back(describe(name, app));
        return all;
    }

    json AppHost::about(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const App* app = find(name);
        if (!app) throw CallError(404, "there is no app " + name);
        return describe(name, *app);
    }

    std::vector<std::string> AppHost::names()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::string> all;
        for (const auto& [name, app] : m_apps) all.push_back(name);
        return all;
    }

    std::optional<bool> AppHost::isPublic(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const App* app = find(name);
        return app ? std::optional(app->definition.isPublic) : std::nullopt;
    }

    void AppHost::put(const std::string& name, const json& source)
    {
        if (!validName(name)) throw CallError(400, "an app's name has letters, digits, -, _ and . only");
        AppDefinition definition;
        try
        {
            definition = AppDefinition::from(source, m_folder.empty() ? fs::current_path() : m_folder);
        }
        catch (const std::exception& e)
        {
            throw CallError(400, e.what());
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        App& app = m_apps[name];
        app.definition = std::move(definition);
        app.fromFolder = false;
        app.restartFile = changeOf(fs::path(app.definition.appDir) / "restart.txt");
        retire(app, true);
    }

    bool AppHost::remove(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        App* app = find(name);
        if (!app) return false;
        retire(*app, false);
        m_apps.erase(name);
        m_changed.notify_all();
        return true;
    }

    bool AppHost::restart(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        App* app = find(name);
        if (app) retire(*app, true);
        return app != nullptr;
    }

    void AppHost::retire(App& app, bool startAgain)
    {
        for (const auto& process : app.processes)
        {
            app.wanted = app.wanted || (startAgain && process->connections > 0);
            process->retired = true;
            if (process->state == Process::State::Ready) stopProcess(process); // else run() does, when it has started
            process->state = Process::State::Ended;
        }
        app.processes.clear();
        app.failures = 0;
        app.notBefore = Clock::now();
        m_changed.notify_all();
    }

    // ---- processes ----

    void AppHost::stopProcess(const std::shared_ptr<Process>& process)
    {
        m_registry.inBackground([this, id = process->sessionId] {
            // Interrupted, runApp() returns, and what the app has asked for at its end (onStop()) is done.
            const auto session = m_registry.getSession(id);
            if (session && session->queue && session->queue->busy())
            {
                m_registry.sendInterrupt(id, adrastea::newGuid().toString());
                for (int i = 0; i < 250 && session->queue->busy() && !m_registry.stopping(); ++i) std::this_thread::sleep_for(20ms);
            }
            m_registry.stopSession(id);
        });
    }

    void AppHost::failed(App& app)
    {
        ++app.failures;
        app.notBefore = Clock::now() + std::min<Clock::duration>(1s * (1 << std::min(app.failures - 1, 6)), 60s);
    }

    json AppHost::lastWords(const std::string& sessionId, const std::string& error)
    {
        std::string log, why = error;
        const auto session = sessionId.empty() ? nullptr : m_registry.getSession(sessionId);
        const json history = session && session->history ? json::parse(session->history->toJson(), nullptr, false) : json();
        if (history.is_array() && !history.empty())
        {
            for (const json& message : history.back().value("messages", json::array()))
            {
                const std::string type = message.value("msg_type", "");
                if (type == "stream") log += message["content"].value("text", "");
                if (type == "error" && why.empty()) why = message["content"].value("evalue", "");
            }
        }
        if (log.size() > kLogBytes)
        {
            std::size_t cut = log.size() - kLogBytes;
            while (cut < log.size() && (static_cast<unsigned char>(log[cut]) & 0xC0) == 0x80) ++cut;
            log.erase(0, cut);
        }
        return { { "at", nowMs() }, { "error", why }, { "log", log } };
    }

    void AppHost::startProcess(const std::string& name, App& app)
    {
        auto process = std::make_shared<Process>();
        app.processes.push_back(process);
        app.wanted = false;
        m_registry.inBackground([this, name, definition = app.definition, process] { run(name, definition, process); });
    }

    void AppHost::run(const std::string& name, const AppDefinition& definition, const std::shared_ptr<Process>& process)
    {
        std::string error, sessionId;
        int port = 0;
        const auto unwanted = [&] {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_stopping || process->retired;
        };
        try
        {
            SessionOptions options = definition.session;
            options.app = name;
            sessionId = m_registry.createSession(options, error, unwanted);
            if (!sessionId.empty())
            {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    process->sessionId = sessionId;
                }
                Ask ask;
                ask.sessionId = sessionId;
                ask.what = "shiny";
                ask.cancelled = unwanted;
                ask.args = { { "appDir", definition.appDir }, { "readyTimeout", std::chrono::milliseconds(definition.start).count() } };
                port = json::parse(prepare(m_registry, ask)()).value("port", 0);
            }
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }

        json words = port == 0 ? lastWords(sessionId, error) : json();
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            App* app = find(name);
            const auto mine = app ? std::find(app->processes.begin(), app->processes.end(), process) : decltype(app->processes.begin()){};
            const bool kept = app && mine != app->processes.end() && !process->retired;
            if (port != 0 && kept)
            {
                process->port = port;
                process->state = Process::State::Ready;
                process->readySince = process->lastUsed = Clock::now();
                sessionId.clear(); // it stays
            }
            else if (kept)
            {
                process->state = Process::State::Ended;
                app->processes.erase(mine);
                app->lastEnd = std::move(words);
                failed(*app);
                std::cerr << "[themisto] the app " << name << " did not start: " << error << std::endl;
            }
        }
        m_changed.notify_all();
        if (!sessionId.empty()) m_registry.stopSession(sessionId);
    }

    void AppHost::keep()
    {
        auto nextLook = Clock::now();
        std::unique_lock<std::mutex> lock(m_mutex);
        while (!m_stopping && !m_registry.stopping())
        {
            if (!m_folder.empty() && Clock::now() >= nextLook)
            {
                nextLook = Clock::now() + 2s;
                lock.unlock();
                try
                {
                    readFolder();
                }
                catch (const std::exception&)
                {
                    // changed as it was read: the next look finds it as it is
                }
                lock.lock();
            }

            struct End
            {
                std::string app;
                std::string sessionId;
            };
            std::vector<End> ends;
            for (auto& [name, app] : m_apps)
            {
                // Those that have ended, by themselves or not: the app stopped, or its R did.
                std::erase_if(app.processes, [&, &name = name, &app = app](const std::shared_ptr<Process>& process) {
                    if (process->state != Process::State::Ready) return false;
                    const auto session = m_registry.getSession(process->sessionId);
                    if (session && session->status == SessionStatus::Ready && session->queue && session->queue->busy())
                    {
                        if (Clock::now() - process->readySince > kRanWell) app.failures = 0;
                        return false;
                    }
                    process->state = Process::State::Ended;
                    // (its connections end before it is seen to have ended)
                    app.wanted = app.wanted || process->connections > 0 || (process->leftVisitors && Clock::now() - *process->leftVisitors < kExpected);
                    if (Clock::now() - process->readySince < kRanWell) failed(app);
                    ends.push_back({ name, process->sessionId });
                    return true;
                });

                if (const auto changed = changeOf(fs::path(app.definition.appDir) / "restart.txt"); changed != app.restartFile)
                {
                    app.restartFile = changed;
                    retire(app, true);
                }

                // Those nobody has been at for a while.
                std::size_t spare = app.processes.size() - std::min(app.processes.size(), app.definition.minProcesses);
                std::erase_if(app.processes, [&, &app = app](const std::shared_ptr<Process>& process) {
                    if (spare == 0 || app.definition.idle.count() == 0 || process->state != Process::State::Ready || process->connections + process->requests > 0 ||
                        Clock::now() - process->lastUsed < app.definition.idle) return false;
                    --spare;
                    process->state = Process::State::Ended;
                    stopProcess(process);
                    return true;
                });

                if (Clock::now() >= app.notBefore && (app.processes.size() < app.definition.minProcesses || (app.wanted && app.processes.empty())))
                {
                    startProcess(name, app);
                }
            }

            if (!ends.empty())
            {
                lock.unlock();
                for (const End& end : ends)
                {
                    auto session = m_registry.getSession(end.sessionId);
                    json words = lastWords(end.sessionId, session && session->status != SessionStatus::Ready ? "its R process ended" : "");
                    session.reset();
                    m_registry.stopSession(end.sessionId);
                    std::lock_guard<std::mutex> again(m_mutex);
                    if (App* app = find(end.app)) app->lastEnd = std::move(words);
                }
                lock.lock();
            }
            m_changed.wait_for(lock, 250ms);
        }
    }

    // ---- for visitors ----

    std::shared_ptr<AppHost::Visit> AppHost::visit(const std::string& name, const std::string& processId, bool connection, const std::function<bool()>& cancelled)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        std::shared_ptr<Process> awaited; // the one this visitor saw starting
        for (;;)
        {
            App* app = find(name);
            if (!app) throw CallError(404, "there is no app " + name);
            if (m_stopping || m_registry.stopping() || (cancelled && cancelled())) throw CallError(503, "The request was cancelled", kCancelled);

            std::shared_ptr<Process> chosen;
            bool starting = false;
            for (const auto& process : app->processes)
            {
                if (process->state == Process::State::Starting)
                {
                    starting = true;
                    if (!awaited) awaited = process;
                }
                if (process->state != Process::State::Ready) continue;
                if (process->id == processId)
                {
                    chosen = process;
                    break;
                }
                if (!chosen || process->load() < chosen->load()) chosen = process;
            }

            const bool mayStart = !starting && app->processes.size() < app->definition.processes && Clock::now() >= app->notBefore;
            if (chosen)
            {
                const bool returning = chosen->id == processId;
                // Full: those who come next get another process. Who is here now need not wait for it.
                if (!returning && mayStart && chosen->load() >= app->definition.connectionsPerProcess) startProcess(name, *app);
                if (connection)
                {
                    ++chosen->connections;
                    if (!chosen->expected.empty()) chosen->expected.pop_front();
                }
                else
                {
                    ++chosen->requests;
                    if (!returning) chosen->expected.push_back(Clock::now());
                }
                return std::make_shared<Visit>(*this, chosen, connection);
            }

            const bool gaveUp = awaited && awaited->state == Process::State::Ended && !awaited->retired;
            if (gaveUp || (!starting && Clock::now() < app->notBefore)) throw CallError(503, "The app can't be started at the moment", "AppNotStarted");
            if (!starting)
            {
                startProcess(name, *app);
                awaited = app->processes.back();
            }
            m_changed.wait_for(lock, 100ms);
        }
    }

    AppHost::Visit::~Visit()
    {
        std::lock_guard<std::mutex> lock(m_host.m_mutex);
        --(m_connection ? m_process->connections : m_process->requests);
        m_process->lastUsed = Clock::now();
        if (m_connection) m_host.m_changed.notify_all(); // it may be the app that ended
    }

    void AppHost::Visit::appLeft()
    {
        std::lock_guard<std::mutex> lock(m_host.m_mutex);
        m_process->leftVisitors = Clock::now();
    }

    int AppHost::Visit::port() const { return m_process->port; }
    const std::string& AppHost::Visit::processId() const { return m_process->id; }
}
