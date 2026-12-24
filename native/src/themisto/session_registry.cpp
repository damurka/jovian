#include "session_registry.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <thread>

#include "adrastea/guid.hpp"
#include "adrastea/message.hpp"
#include "adrastea/middleware.hpp"

#include "kernel_calls.hpp"
#include "warm_kernels.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace themisto
{
    namespace
    {
        // Of the text that a kernel not our own sends in one piece, so much is passed on (its beginning and its end)
        constexpr std::size_t kMostForeignOutput = 32u << 20;

        // Unlike the addon (native/src/elara/bridge/engine.cpp's
        // setupEnvironment()), which can mutate PATH *after* the process
        // already started and still have it take effect (require()/dlopen
        // resolves the addon's own DLL imports at that later point), a
        // spawned elara.exe needs R's bin directory on PATH *before*
        // CreateProcess -- Windows resolves an EXE's own DLL imports (R.dll
        // etc, linked via R_LIBRARIES) at process/module load time, which
        // happens before main() (and hence setupEnvironment()) ever runs.
        // Session creation is already serialized on m_registrationMutex, so
        // mutating this process's own PATH here and leaving it prepended is
        // safe -- no concurrent createSessionWithId() can observe a
        // different rPath mid-spawn. (Other threads may read it meanwhile, which
        // Windows allows. Elsewhere a setenv() while another thread is in
        // getenv() can crash, and there is no need: R's libraries are found
        // through LD_LIBRARY_PATH, set in the child, kernel_process.cpp.)
#ifdef _WIN32
        void ensureRBinOnPath(const std::string& rHome, const std::string& rPath)
        {
            std::string rBinDir = !rPath.empty() ? rPath : (!rHome.empty() ? rHome + "/bin/x64" : std::string());
            if (rBinDir.empty())
            {
                return;
            }
            for (auto& c : rBinDir)
            {
                if (c == '/') c = '\\';
            }

            char currentPath[32768] = { 0 };
            GetEnvironmentVariableA("PATH", currentPath, sizeof(currentPath));
            std::string path(currentPath);
            if (path.find(rBinDir) != std::string::npos)
            {
                return;
            }
            std::string newPath = rBinDir + ";" + path;
            SetEnvironmentVariableA("PATH", newPath.c_str());
        }
#else
        void ensureRBinOnPath(const std::string&, const std::string&) {}
#endif
    }

    namespace
    {
        // Requests that run no code of the user's: they leave the variables as they are.
        const std::set<std::string> kOnlyLook = {
            "complete_request", "inspect_request", "is_complete_request", "kernel_info_request", "history_request",
            "comm_info_request", "interrupt_request"
        };
        const std::string kTooMany = "the limit of ";
    }

    std::string toString(SessionStatus status)
    {
        switch (status)
        {
            case SessionStatus::Starting: return "starting";
            case SessionStatus::Ready: return "ready";
            case SessionStatus::Stopped: return "stopped";
            case SessionStatus::Crashed: return "crashed";
        }
        return "unknown";
    }

    SessionOptions sessionOptionsFrom(const json& body)
    {
        SessionOptions options;
        options.kernelType = body.value("kernelType", "r");
        options.rHome = body.value("rHome", "");
        options.rPath = body.value("rPath", "");
        options.rLibs = body.value("rLibs", "");
        options.pandocPath = body.value("pandocPath", "");
        options.pythonHome = body.value("pythonHome", "");
        options.pythonPath = body.value("pythonPath", "");
        options.venvPath = body.value("venvPath", "");
        options.stataHome = body.value("stataHome", "");
        options.stataEdition = body.value("stataEdition", "");
        options.arkPath = body.value("arkPath", "");
        options.kernelName = body.value("kernelName", "");
        if (body.contains("kernelArgv") && body["kernelArgv"].is_array())
        {
            for (const auto& arg : body["kernelArgv"])
            {
                if (arg.is_string())
                {
                    options.kernelArgv.push_back(arg.get<std::string>());
                }
            }
        }
        options.kernelInterruptMode = body.value("kernelInterruptMode", "");
        if (body.contains("kernelEnv") && body["kernelEnv"].is_object())
        {
            for (const auto& [name, value] : body["kernelEnv"].items())
            {
                if (value.is_string())
                {
                    options.kernelEnv[name] = value.get<std::string>();
                }
            }
        }
        options.workingDirectory = body.value("workingDirectory", "");
        options.busyHelper = body.value("busyHelper", true);
        options.queueSize = body.value("queueSize", options.queueSize);
        if (body.contains("limits") && body["limits"].is_object())
        {
            options.limits.memoryMb = (std::max)(0LL, body["limits"].value("memoryMb", 0LL));
            options.limits.runningSeconds = (std::max)(0LL, body["limits"].value("runningSeconds", 0LL));
        }
        return options;
    }

    std::string libraryOf(const SessionOptions& options)
    {
        if (options.kernelType == "python") return libraryKey(options.venvPath);
        if (options.kernelType != "r") return "";
        const std::vector<std::string> libraries = splitPathList(options.rLibs);
        return libraries.empty() ? "" : libraryKey(libraries.front());
    }

    Session::~Session()
    {
        polling = false;
        if (pollThread.joinable())
        {
            pollThread.join();
        }
        if (!connectionFile.empty())
        {
            std::error_code ec;
            std::filesystem::remove(connectionFile, ec);
        }
    }

    namespace
    {
        std::vector<std::string> kernelTypes(const std::map<std::string, std::string>& kernelExePaths)
        {
            std::vector<std::string> types;
            for (const auto& [type, path] : kernelExePaths) types.push_back(type);
            return types;
        }
    }

    SessionRegistry::SessionRegistry(std::map<std::string, std::string> kernelExePaths, std::string registrationIp, std::size_t replayBytes)
        : m_kernelExePaths(std::move(kernelExePaths))
        , m_kernelSpecs(kernelTypes(m_kernelExePaths))
        , m_replayBytes(replayBytes)
        , m_registrationIp(std::move(registrationIp))
        , m_busyHelpers(std::make_unique<BusyHelpers>(*this))
    {
    }

    void SessionRegistry::stopAll()
    {
        m_stopping = true;
        std::vector<std::string> ids;
        {
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            for (const auto& [id, session] : m_sessions) ids.push_back(id);
        }
        std::vector<std::thread> stops;
        for (const std::string& id : ids)
        {
            try
            {
                stops.emplace_back([this, id] { stopSession(id); });
            }
            catch (const std::system_error&)
            {
                stopSession(id); // (no thread to be had)
            }
        }
        for (std::thread& stop : stops) stop.join();
    }

    void SessionRegistry::inBackground(std::function<void()> work)
    {
        std::lock_guard<std::mutex> lock(m_backgroundMutex);
        std::erase_if(m_background, [](Background& one) {
            if (!*one.done) return false;
            one.thread.join();
            return true;
        });
        auto done = std::make_shared<std::atomic<bool>>(false);
        std::thread thread([work = std::move(work), done]() mutable {
            try
            {
                work();
            }
            catch (const std::exception& e)
            {
                std::cerr << "[themisto] " << e.what() << std::endl;
            }
            work = nullptr; // what it holds is let go of here, not when the thread is joined
            *done = true;
        });
        m_background.push_back({ std::move(thread), std::move(done) });
    }

    std::unique_lock<std::recursive_mutex> SessionRegistry::lockSession(const std::string& id, const std::function<bool()>& giveUp)
    {
        // (the mutex outlives the lock: they are never erased)
        std::unique_lock<std::recursive_mutex> lock(*getSessionOperationLock(id), std::defer_lock);
        if (!giveUp)
        {
            lock.lock();
            return lock;
        }
        while (!lock.try_lock())
        {
            if (giveUp()) return lock;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (giveUp()) lock.unlock();
        return lock;
    }

    std::shared_ptr<std::recursive_mutex> SessionRegistry::getSessionOperationLock(const std::string& id)
    {
        std::lock_guard<std::mutex> lock(m_sessionLocksMutex);
        auto it = m_sessionOperationLocks.find(id);
        if (it == m_sessionOperationLocks.end())
        {
            it = m_sessionOperationLocks.emplace(id, std::make_shared<std::recursive_mutex>()).first;
        }
        return it->second;
    }

    SessionRegistry::~SessionRegistry()
    {
        m_stopping = true;
        m_busyHelpers.reset(); // their threads use the rest
        m_warmKernels.reset();
        for (;;) // (one may have started another)
        {
            std::vector<Background> running;
            {
                std::lock_guard<std::mutex> lock(m_backgroundMutex);
                running.swap(m_background);
            }
            if (running.empty()) break;
            for (Background& one : running) one.thread.join();
        }
        for (const auto& session : sessions()) // and so do theirs
        {
            if (session->queue) session->queue->close();
        }
        // Safety net only, for sessions the caller never explicitly
        // stopped -- skip anything stopSession() already tore down.
        // stopChannels()/kill() aren't safe to call twice: stopChannels()
        // signals and joins the client's iopub/heartbeat threads, and a
        // second call blocks forever sending a stop signal nothing is
        // listening for anymore (those threads already exited after the
        // first call), which hung this exact path before this guard.
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        for (auto& [id, session] : m_sessions)
        {
            if (session->status.load() == SessionStatus::Stopped)
            {
                continue;
            }
            if (session->client)
            {
                session->client->stopChannels();
            }
            if (session->process)
            {
                session->process->kill();
            }
        }
    }

    std::string SessionRegistry::startRegistrationListener()
    {
        // no port: the listener binds a free one itself (below), which is the one kernels are told
        m_registrationPort.clear();

        // One registration key for this supervisor's whole lifetime, shared
        // by every kernel it spawns. ClientHandshakeZmqImpl::waitForConfiguration()
        // (native/src/adrastea/transport/client/client_handshake_zmq.cpp) forces the
        // returned KernelConfiguration's key to match the *registration*
        // key it was constructed with -- i.e. per-session key rotation
        // isn't something the existing handshake protocol supports without
        // rebinding a fresh registration socket per session. This is still
        // a strict improvement over the addon's current hardcoded literal
        // ("shared-secret-key" in engine.cpp), and matches the
        // codebase's existing security posture rather than exceeding it.
        m_registrationKey = adrastea::newGuid().toString();

        adrastea::RegistrationConfiguration regConfig;
        regConfig.m_transport = "tcp";
        regConfig.m_signatureScheme = "hmac-sha256";
        regConfig.m_key = m_registrationKey;
        regConfig.m_registrationIp = m_registrationIp;
        regConfig.m_registrationPort = m_registrationPort;

        m_registrationContext = adrastea::makeZmqContext();
        m_registrationListener = std::make_unique<adrastea::ClientHandshakeZmq>(*m_registrationContext, regConfig);

        // The port the listener bound, which is what kernels are told to dial.
        m_registrationPort = m_registrationListener->getRegistrationPort();

        return m_registrationPort;
    }

    adrastea::KernelConfiguration SessionRegistry::startJupyterKernel(Session& session, const SessionOptions& options, KernelProcessOptions procOptions)
    {
        adrastea::KernelConfiguration config;
        config.m_ip = "127.0.0.1";
        config.m_key = adrastea::newGuid().toString();
        // five distinct free ports (findFreePort() could hand the same one out twice before the kernel binds any)
        std::set<std::string> taken;
        auto freePort = [&taken]() {
            for (;;)
            {
                std::string port = adrastea::findFreePort();
                if (taken.insert(port).second)
                {
                    return port;
                }
            }
        };
        config.m_shellPort = freePort();
        config.m_iopubPort = freePort();
        config.m_stdinPort = freePort();
        config.m_controlPort = freePort();
        config.m_hbPort = freePort();

        session.connectionFile = std::filesystem::temp_directory_path() / ("jovian-kernel-" + session.id + ".json");
        json connection = {
            { "transport", config.m_transport },
            { "ip", config.m_ip },
            { "key", config.m_key },
            { "signature_scheme", config.m_signatureScheme },
            { "shell_port", std::stoi(config.m_shellPort) },
            { "iopub_port", std::stoi(config.m_iopubPort) },
            { "stdin_port", std::stoi(config.m_stdinPort) },
            { "control_port", std::stoi(config.m_controlPort) },
            { "hb_port", std::stoi(config.m_hbPort) }
        };
        std::ofstream(session.connectionFile, std::ios::binary) << connection.dump();

        // the rest of the kernel's command, "{connection_file}" replaced by the file's path wherever it appears
        const std::string placeholder = "{connection_file}";
        const std::string connectionPath = session.connectionFile.string();
        std::vector<std::string> args;
        for (std::size_t i = 1; i < options.kernelArgv.size(); ++i)
        {
            std::string arg = options.kernelArgv[i];
            for (std::size_t at = arg.find(placeholder); at != std::string::npos; at = arg.find(placeholder, at + connectionPath.size()))
            {
                arg.replace(at, placeholder.size(), connectionPath);
            }
            args.push_back(std::move(arg));
        }
        if (args.empty())
        {
            throw std::runtime_error("the kernel's command has no arguments: it needs \"{connection_file}\" to know its ports");
        }
        procOptions.explicitArgs = std::move(args);
        procOptions.extraEnv = options.kernelEnv;
        procOptions.interruptBySignal = options.kernelInterruptMode != "message";
        procOptions.key = config.m_key;

        session.process = std::make_unique<KernelProcess>(procOptions);
        session.process->start();
        return config;
    }

    bool SessionRegistry::answers(Session& session, std::chrono::milliseconds timeout)
    {
        // A kernel opens all its ports before it answers anything, and answers only what is signed with its own key.
        json header = adrastea::makeHeader("kernel_info_request", "client_user", session.id);
        session.firstRequest = header.value("msg_id", "");
        session.client->sendOnShell(adrastea::Message({ "client_id" }, std::move(header), json::object(), json::object(), json::object(), adrastea::buffer_sequence()));
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (session.process->isAlive() && std::chrono::steady_clock::now() < until)
        {
            try
            {
                const auto reply = session.client->receiveOnShell(false);
                if (reply && reply->parentHeader().value("msg_id", "") == session.firstRequest) return true;
                if (reply) continue;
            }
            catch (const std::exception&)
            {
                // not signed with this kernel's key, so not from it
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    }

    Lasting SessionRegistry::newLasting(const std::string& id, const SessionOptions& options)
    {
        Lasting lasting;
        lasting.hub = std::make_shared<SessionHub>(m_replayBytes);
        if (options.role != SessionRole::User && options.role != SessionRole::Warm) return lasting;

        CellQueue::Outside outside;
        outside.send = [this, id](const CellQueue::Cell& cell, const std::function<bool()>& giveUp) {
            return std::string(sendExecute(id, cell.id, cell.code, cell.options, cell.client, giveUp) ? "" : "session not found");
        };
        outside.interrupt = [this, id](const std::string& msgId, const std::function<bool()>& giveUp) { sendInterrupt(id, msgId, giveUp); };
        outside.tell = [hub = std::weak_ptr<SessionHub>(lasting.hub)](SessionHub::SubscriberId client, const json& frame) {
            if (auto h = hub.lock()) h->tell(client, frame);
        };
        CellQueue::Timing timing;
        timing.longest = std::chrono::seconds(options.limits.within(m_limits).runningSeconds);
        lasting.queue = std::make_shared<CellQueue>(std::move(outside), options.queueSize, timing);
        lasting.history = std::make_shared<ExecutionHistory>();
        Listener watcher;
        watcher.onMessage = [queue = lasting.queue, history = lasting.history](const RelayedMessage& message) {
            history->see(message); // first: whoever is told that a cell is over finds all of it there
            queue->see(message);
        };
        watcher.onEvent = [queue = lasting.queue, history = lasting.history](SessionEvent event, const std::string&) {
            queue->onEvent(event);
            history->save();
        };
        lasting.hub->watch(std::move(watcher));
        lasting.jobs = std::make_shared<Jobs>(lasting.hub, lasting.queue);
        return lasting;
    }

    std::string SessionRegistry::createSession(SessionOptions options, std::string& error, const std::function<bool()>& cancelled)
    {
        std::string id = adrastea::newGuid().toString();
        const bool counted = m_maxPerUser > 0 && options.role == SessionRole::User && options.app.empty();
        if (counted)
        {
            const auto all = sessions();
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            const auto theirs = std::count_if(all.begin(), all.end(), [&](const auto& session) { return session->options.app.empty() && session->options.owner == options.owner; });
            std::size_t& starting = m_starting[options.owner];
            if (static_cast<std::size_t>(theirs) + starting >= m_maxPerUser)
            {
                error = kTooMany + std::to_string(m_maxPerUser) + " sessions is reached: stop one first";
                return std::string();
            }
            ++starting;
        }
        struct Counted
        {
            std::function<void()> undo;
            ~Counted() { if (undo) undo(); }
        } count;
        if (counted) count.undo = [this, owner = options.owner] {
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            --m_starting[owner];
        };
        // Using its library from here on, though its kernel has yet to start (the packages session is the install's own).
        LibraryUse::Lease starting;
        if (const std::string library = libraryOf(options); !library.empty() && options.role != SessionRole::Packages)
        {
            starting = m_libraryUse.start(library, [&] {
                std::cerr << "[themisto] waiting for the install into " << library << " to finish before starting a session on it" << std::endl;
            }, [&] { return stopping() || (cancelled && cancelled()); });
            if (!starting)
            {
                error = "the session was not started: its library was held by an install when the request was cancelled";
                return std::string();
            }
        }
        if (stopping())
        {
            error = "the supervisor is stopping";
            return std::string();
        }
        // (the role first: m_warmKernels' own thread comes here too, while m_warmKernels is being set or reset)
        if (options.role == SessionRole::User && options.app.empty() && m_warmKernels)
        {
            SessionOptions resolved = options;
            const std::string warm = resolve(resolved) ? m_warmKernels->take(resolved, cancelled) : "";
            if (!warm.empty())
            {
                keepHistory(warm);
                return warm;
            }
        }
        Lasting lasting = newLasting(id, options);
        const std::string created = createSessionWithId(id, std::move(options), error, std::move(lasting));
        if (!created.empty()) keepHistory(created);
        return created;
    }

    void SessionRegistry::keepWarm(std::size_t count)
    {
        m_warmKernels = std::make_unique<WarmKernels>(*this, count);
    }

    void SessionRegistry::stopWarmOn(const std::string& library)
    {
        if (m_warmKernels) m_warmKernels->stopOn(library);
    }

    bool SessionRegistry::resolve(SessionOptions& options)
    {
        std::string error;
        if (!options.kernelName.empty() && !resolveKernelName(options, error)) return false;
        findMissingRuntimes(options);
        options.limits = options.limits.within(m_limits);
        return true;
    }

    bool SessionRegistry::handOver(const std::string& id, const SessionOptions& options, const std::function<bool()>& cancelled)
    {
        std::error_code ec;
        const std::string folder = options.workingDirectory.empty() ? std::filesystem::current_path(ec).string() : options.workingDirectory;
        if (!std::filesystem::is_directory(folder, ec)) return false; // (why, a kernel's start says)
        const auto refused = [&](const std::string& why) {
            std::cerr << "[themisto] a warm kernel (" << id << ") is not used: " << why << std::endl;
            return false;
        };
        // (a JSON string is a valid R and Python string)
        const std::string text = json(std::filesystem::absolute(folder, ec).string()).dump(-1, ' ', false, json::error_handler_t::replace);
        const std::string move = options.kernelType == "r" ? "{ base::setwd(" + text + "); 'moved' }" : "__import__('os').chdir(" + text + ") or 'moved'";
        try
        {
            KernelWait wait;
            wait.timeout = std::chrono::seconds(5);
            wait.cancelled = cancelled;
            const json reply = executeAndWait(*this, id, "", { { "silent", true }, { "storeHistory", false }, { "userExpressions", { { "moved", move } } } }, wait);
            const std::string said = reply.dump(-1, ' ', false, json::error_handler_t::replace);
            if (said.find("text/plain") == std::string::npos) return refused("it answered " + said.substr(0, 500));
        }
        catch (const std::exception& e)
        {
            return refused(e.what());
        }
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        const auto found = m_sessions.find(id);
        if (found == m_sessions.end() || found->second->status != SessionStatus::Ready) return refused("it has ended");
        found->second->options = options;
        return true;
    }

    void SessionRegistry::keepHistory(const std::string& id)
    {
        const auto session = m_historyStore ? getSession(id) : nullptr;
        if (!session || !session->history) return;
        const SessionOptions& options = session->options;
        session->history->keepIn(m_historyStore, id, {
            { "kernelType", options.kernelType }, { "kernelName", options.kernelName }, { "workingDirectory", options.workingDirectory },
            { "created", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() }
        });
    }

    bool SessionRegistry::isLimit(const std::string& error)
    {
        return error.starts_with(kTooMany);
    }

    void SessionRegistry::watchRunning()
    {
        // The queue has the first word (a cell's timeout, with its answer), and an interrupt some time to work.
        constexpr auto kAfterQueue = std::chrono::seconds(1);
        constexpr auto kAfterInterrupt = std::chrono::seconds(10);
        std::map<std::string, std::string> interrupted; // the execution, by session
        while (!m_stopping)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const auto now = std::chrono::steady_clock::now();
            for (const auto& session : sessions())
            {
                const auto limit = std::chrono::seconds(session->options.limits.runningSeconds);
                const auto work = limit.count() > 0 && session->status == SessionStatus::Ready ? session->hub->work() : std::nullopt;
                if (!work || now - work->since < limit + kAfterQueue || session->cells->isUnlimited(work->id))
                {
                    interrupted.erase(session->id);
                    continue;
                }
                const auto giveUp = [this] { return m_stopping.load(); };
                if (interrupted[session->id] != work->id)
                {
                    interrupted[session->id] = work->id;
                    std::cerr << "[themisto] session " << session->id << ": interrupted after running for " << limit.count() << " s, its limit" << std::endl;
                    sendInterrupt(session->id, adrastea::newGuid().toString(), giveUp);
                }
                else if (now - work->since > limit + kAfterQueue + kAfterInterrupt)
                {
                    const auto opLock = lockSession(session->id, giveUp);
                    if (!opLock || session->expectingExit || !session->process) continue;
                    {
                        std::lock_guard<std::mutex> lock(session->endedMutex);
                        session->endedWhy = "the kernel was ended: it ran for more than " + std::to_string(limit.count()) +
                                            " s, the session's limit, and could not be interrupted";
                    }
                    session->process->terminate();
                }
            }
        }
    }

    bool SessionRegistry::resolveKernelName(SessionOptions& options, std::string& error)
    {
        auto spec = m_kernelSpecs.find(options.kernelName);
        if (!spec)
        {
            error = "no kernel named '" + options.kernelName + "' is installed";
            return false;
        }
        if (!spec->usable)
        {
            error = "the kernel '" + options.kernelName + "' can't be started: " + spec->problem;
            return false;
        }
        options.kernelType = spec->kernelType;
        if (spec->kernelType == "jupyter")
        {
            options.kernelArgv = spec->argv;
            options.kernelInterruptMode = spec->interruptMode;
            for (const auto& [name, value] : spec->env) options.kernelEnv.emplace(name, value); // the caller's win
        }
        return true;
    }

    void SessionRegistry::findMissingRuntimes(SessionOptions& options)
    {
        auto find = [this](std::string& home, RuntimeKind kind) {
            if (!home.empty()) return;
            if (auto installation = m_kernelSpecs.runtime(kind)) home = installation->home;
        };
        if (options.kernelType == "r" || options.kernelType == "ark") find(options.rHome, RuntimeKind::R);
        if (options.kernelType == "python") find(options.pythonHome, RuntimeKind::Python);
        if (options.kernelType == "stata") find(options.stataHome, RuntimeKind::Stata);
        if (options.kernelType == "ark" && options.arkPath.empty() && !m_kernelExePaths.count("ark")) options.arkPath = findArk();
    }

    std::string SessionRegistry::createSessionWithId(const std::string& id, SessionOptions options, std::string& error,
                                                     Lasting lasting)
    {
        if (!options.kernelName.empty() && !resolveKernelName(options, error))
        {
            return std::string();
        }

        findMissingRuntimes(options);
        if (options.role == SessionRole::User || options.role == SessionRole::Warm) options.limits = options.limits.within(m_limits);

        // Ark (Posit's R kernel) is not shipped with Jovian: its executable
        // comes with the request (arkPath), or is found.
        std::string kernelExePath;
        if (options.kernelType == "jupyter")
        {
            if (!options.kernelArgv.empty())
            {
                kernelExePath = options.kernelArgv.front();
            }
        }
        else if (options.kernelType == "ark" && !options.arkPath.empty())
        {
            kernelExePath = options.arkPath;
        }
        else if (auto exeIt = m_kernelExePaths.find(options.kernelType); exeIt != m_kernelExePaths.end())
        {
            kernelExePath = exeIt->second;
        }
        if (kernelExePath.empty())
        {
            error = options.kernelType == "jupyter"
                ? std::string("kernelType 'jupyter' needs kernelArgv: the kernel's command, from its kernel.json")
                : options.kernelType == "ark"
                ? std::string("kernelType 'ark' needs arkPath: the ark executable (Positron ships one)")
                : "no kernel executable is configured for kernelType '" + options.kernelType +
                    "' (this supervisor was started without one -- see main.cpp's kernel discovery)";
            return std::string();
        }
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(kernelExePath, ec))
            {
                error = "kernel executable not found: " + kernelExePath;
                return std::string();
            }
        }

        try
        {
            needRoom();
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return std::string();
        }

        auto session = std::make_shared<Session>();
        session->id = id;
        session->options = options;
        static_cast<Lasting&>(*session) = std::move(lasting);

        KernelProcessOptions procOptions;
        procOptions.kernelExePath = kernelExePath;
        procOptions.rHome = options.rHome;
        procOptions.rPath = options.rPath;
        procOptions.rLibs = options.rLibs;
        procOptions.pandocPath = options.pandocPath;
        procOptions.pythonHome = options.pythonHome;
        procOptions.pythonPath = options.pythonPath;
        procOptions.venvPath = options.venvPath;
        procOptions.stataHome = options.stataHome;
        procOptions.stataEdition = options.stataEdition;
        procOptions.workingDirectory = options.workingDirectory;
        if (!options.app.empty()) procOptions.extraEnv = options.kernelEnv;
        procOptions.memoryLimitBytes = static_cast<std::uint64_t>(options.limits.memoryMb) << 20;
        procOptions.registrationIp = m_registrationIp;
        procOptions.registrationPort = m_registrationPort;

        adrastea::KernelConfiguration kernelConfig;
        bool started = false;
        const auto howItEnded = [&session] {
            const std::string said = session->process->lastOutput();
            return "the kernel ended while it was starting: " + session->process->describeStatus() + (said.empty() ? "" : ". It said: " + said);
        };
        try
        {
            // Serializes "spawn kernel, then receive its registration" as one
            // atomic step against the single shared registration socket --
            // ClientHandshakeZmqImpl::waitForConfiguration() has no built-in
            // per-caller correlation, so two concurrent createSession() calls
            // could otherwise each receive the *other's* kernel's handshake.
            //
            // waitForConfiguration() used to block on a plain (non-timeout)
            // zmq recv -- a kernel process that failed to start or crashed
            // before registering hung this call indefinitely rather than
            // surfacing an error (confirmed directly: a real createSession()
            // with no R_HOME configured never returned, leaving a live but
            // permanently-stuck themisto.exe behind). Fixed via an rcvtimeo
            // on the underlying router socket (see
            // ClientHandshakeZmqImpl's constructor, client_handshake_zmq.cpp)
            // -- this now throws a clear, actionable error instead.
            if (options.kernelType == "jupyter")
            {
                kernelConfig = startJupyterKernel(*session, options, procOptions);
            }
            else
            {
                std::lock_guard<std::mutex> regLock(m_registrationMutex);

                // Reuse the supervisor's single registration key so the kernel
                // signs both its handshake and its subsequent channel traffic
                // with the key ClientHandshakeZmqImpl::waitForConfiguration()
                // will hand back as the resulting KernelConfiguration's key
                // (see the comment in startRegistrationListener()).
                procOptions.key = m_registrationKey;
                // This launch's id: the registration taken is the one that names it (a kernel of an earlier,
                // timed-out launch registering late is refused). Ark's JEP 66 handshake carries no id.
                procOptions.registrationId = adrastea::newGuid().toString();
                if (options.kernelType == "r" || options.kernelType == "ark")
                {
                    ensureRBinOnPath(options.rHome, options.rPath);
                }

                // Ark takes the standard Jupyter launch: a registration file
                // (JEP 66) naming this supervisor's registration socket and key,
                // instead of Adrastea's --registration-port/--key flags, and R
                // from R_HOME. Removed once it has registered (or failed to).
                std::filesystem::path registrationFile;
                if (options.kernelType == "ark")
                {
                    registrationFile = std::filesystem::temp_directory_path() / ("jovian-ark-" + id + ".json");
                    json registration = {
                        { "transport", "tcp" },
                        { "signature_scheme", "hmac-sha256" },
                        { "ip", m_registrationIp },
                        { "key", m_registrationKey },
                        { "registration_port", std::stoi(m_registrationPort) }
                    };
                    std::ofstream(registrationFile, std::ios::binary) << registration.dump();
                    procOptions.explicitArgs = { "--connection_file", registrationFile.string(), "--session-mode", "notebook" };
                    if (!options.rHome.empty())
                    {
                        procOptions.extraEnv["R_HOME"] = options.rHome;
                    }
                }
                struct RemoveOnExit
                {
                    std::filesystem::path path;
                    ~RemoveOnExit()
                    {
                        std::error_code ec;
                        if (!path.empty()) std::filesystem::remove(path, ec);
                    }
                } removeRegistration{ registrationFile };

                session->process = std::make_unique<KernelProcess>(procOptions);
                session->process->start();
                started = true;

                // Lets waitForConfiguration() fail fast (a poll interval, not
                // the full timeout) the moment this specific process dies,
                // instead of always waiting out the timeout even when the
                // process itself already exited near-instantly (confirmed
                // directly: elara.exe exits in well under 100ms when R can't be
                // loaded, but this used to still take the full 60s to surface).
                KernelProcess* spawnedProcess = session->process.get();
                kernelConfig = m_registrationListener->waitForConfiguration(
                    [spawnedProcess]() { return !spawnedProcess->isAlive(); },
                    options.kernelType == "ark" ? std::string() : procOptions.registrationId);
            }
        }
        catch (const std::exception& e)
        {
            error = e.what();
            // (one that was never started has said all there is to say: no such folder, no such program)
            if (started && !session->process->isAlive()) error = howItEnded();
            return std::string();
        }

        // First that the kernel listens at all. One that registered does; another Jupyter kernel is only just starting,
        // on ports that were free when it was started: when something took one since, it ends, and is given others.
        for (int attempt = 1;; ++attempt)
        {
            const auto ended = [&] { return !session->process->isAlive(); };
            bool listens = false;
            try
            {
                // (its own each time: the names a client's sockets have in it are free again only some time after the client is gone)
                session->zmqContext = adrastea::makeZmqContext();
                session->client = adrastea::makeClientZmq(*session->zmqContext, kernelConfig);
                listens = session->client->waitForStdin(std::chrono::seconds(30), ended);
                if (listens || !ended())
                {
                    // Another project's kernel does not wait for us as ours do, and may send whatever was printed in a
                    // fifth of a second as one message (ipykernel: hundreds of megabytes)
                    if (options.kernelType == "jupyter" || options.kernelType == "ark") session->client->shortenStreams(kMostForeignOutput);
                    session->client->connect();
                    session->client->start();
                }
            }
            catch (const std::exception& e)
            {
                error = std::string("the kernel can't be connected to: ") + e.what();
                session->client.reset();
                return std::string();
            }
            if (listens || !ended())
            {
                // What took a port may be another kernel, which listens too: only an answer tells that this is ours.
                if (!listens || (options.kernelType == "jupyter" && !answers(*session, std::chrono::seconds(30))))
                {
                    if (!ended()) std::cerr << "[themisto] session " << id << ": the kernel does not answer yet; its first requests may be missed" << std::endl;
                }
                if (!ended()) break;
                session->client->stopChannels();
            }
            error = howItEnded();
            session->client.reset();
            if (options.kernelType != "jupyter" || attempt == 3) return std::string();
            std::cerr << "[themisto] session " << id << ": " << error << "; starting it again" << std::endl;
            try
            {
                kernelConfig = startJupyterKernel(*session, options, procOptions);
            }
            catch (const std::exception& e)
            {
                error = e.what();
                return std::string();
            }
            error.clear();
        }

        // client->start() returns once its iopub and heartbeat threads listen (a stop sent before that used to
        // hang). The output channel is joined for certain once the kernel has answered the subscription with
        // its iopub_welcome: waited for, so that the first cell's output is never published before this client
        // hears it. A kernel that sends no welcome (not every Jupyter kernel does) is given half a second.
        if (!session->client->waitForIopubWelcome(std::chrono::milliseconds(options.kernelType == "jupyter" ? 500 : 5000)))
        {
            std::cerr << "[themisto] session " << id << ": no iopub_welcome from the kernel; its first output may be missed" << std::endl;
        }

        std::weak_ptr<Session> weakSession = session;
        session->client->registerKernelStatusListener([weakSession](bool dead) {
            if (!dead)
            {
                return;
            }
            if (auto s = weakSession.lock())
            {
                // Already reported -- most commonly by pollLoop()'s own
                // faster OS-level exit check above, which usually wins this
                // race by tens of seconds for a process that actually
                // exited. Avoids sending the browser a second, redundant
                // kernelExit for the same session. A genuinely stuck-but-
                // still-running kernel (a deadlock, not an exit) is
                // unaffected: that case is never caught by pollLoop()'s
                // isAlive() check at all, only by this heartbeat timeout.
                if (s->status == SessionStatus::Crashed || s->status == SessionStatus::Stopped || s->expectingExit)
                {
                    return;
                }
                s->status = SessionStatus::Crashed;
                // Heartbeat timing out only tells us the kernel stopped
                // answering pings -- it looks identical whether the process
                // genuinely crashed or is merely stuck (deadlock, long
                // blocking native call). Cross-check against the OS process
                // handle to tell those apart before reporting.
                std::string reason = "heartbeat gave up waiting for a response";
                if (s->process)
                {
                    reason += " (" + s->process->describeStatus() + ")";
                }
                s->emitKernelExit(reason);
            }
        });

        session->status = SessionStatus::Ready;

        {
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            m_sessions[id] = session;
        }

        try
        {
            startPolling(session);
        }
        catch (const std::exception& e)
        {
            error = std::string("the kernel can't be listened to: ") + e.what();
            session->polling = false;
            session->client->stopChannels();
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            m_sessions.erase(id);
            return std::string();
        }
        if (options.limits.runningSeconds > 0) std::call_once(m_watching, [this] { inBackground([this] { watchRunning(); }); });
        return id;
    }

    void SessionRegistry::startPolling(const std::shared_ptr<Session>& session)
    {
        session->polling = true;
        session->pollThread = std::thread(&SessionRegistry::pollLoop, this, session.get());
    }

    void SessionRegistry::pollLoop(Session* session)
    {
        auto* client = session->client.get();

        // (what came of answers()' request is nobody's)
        const auto ours = [session](const auto& message) {
            const json& parent = message.parentHeader();
            return !session->firstRequest.empty() && parent.is_object() && parent.value("msg_id", json()) == session->firstRequest;
        };
        auto relay = [session, ours](const char* channel, adrastea::Message message) {
            if (ours(message)) return;
            std::string type = message.header().value("msg_type", "");
            if (type == "shutdown_reply") session->answeredShutdown = true;
            session->hub->publish({ channel, std::move(type), std::make_shared<const adrastea::Message>(std::move(message)) });
        };

        // Some of what is waiting: a kernel that never stops printing would else keep its replies, and its end, from being seen.
        auto drainIopub = [&]() {
            for (int count = 0; count < 500 && client->iopubQueueSize() > 0; ++count)
            {
                if (auto pubOpt = client->popIopubMessage())
                {
                    if (ours(*pubOpt)) continue;
                    std::string topic = pubOpt->topic();
                    session->hub->publish({ "iopub", std::move(topic), std::make_shared<const adrastea::PubMessage>(std::move(*pubOpt)) });
                }
            }
        };

        // Everything currently waiting on the request/reply channels. Shell
        // carries every *_reply (execute/complete/inspect/is_complete/
        // kernel_info/history/comm_info); control carries interrupt_reply
        // and shutdown_reply -- which used to be dropped on the floor,
        // since nothing here ever read the control channel at all; stdin
        // carries input_request (see below).
        auto drainReplyChannels = [&]() {
            while (auto shellOpt = client->receiveOnShell(false))
            {
                relay("shell", std::move(*shellOpt));
            }
            while (auto controlOpt = client->receiveOnControl(false))
            {
                relay("control", std::move(*controlOpt));
            }
            // input_request: the interpreter blocked on e.g. R's readline()
            // or Python's input() (adrastea::blockingInputRequest(), which
            // genuinely blocks the kernel's own single execution thread on
            // a ZMQ recv -- see ClientZmqImpl's stdin channel comment).
            // The WS client answers via a "type": "inputReply" frame
            // (ws_relay.cpp), which reaches sendInputReply() below and is
            // what actually unblocks the kernel.
            while (auto stdinOpt = client->receiveOnStdin(false))
            {
                relay("stdin", std::move(*stdinOpt));
            }
        };

        while (session->polling)
        {
            // Fast, OS-level dead-kernel detection -- independent of, and
            // far faster than, the ZMQ heartbeat's worst-case detection
            // window (4 failed round trips x 20s timeout =~ 60-80s). An
            // externally killed process (Task Manager, a segfault,
            // os._exit()/quit()) is visible within one poll interval
            // (~5ms).
            //
            // Sampled BEFORE draining, and the drain runs either way: a
            // kernel that exits right after publishing its final messages
            // (shutdown_reply on control, iopub "shutdown", a last stream
            // chunk) must have those relayed, not lost to the exit check
            // winning the race.
            const bool exited = session->process && !session->process->isAlive();

            drainIopub();
            drainReplyChannels();

            if (exited)
            {
                // The rest of what it said may still be on its way here.
                for (int quiet = 0; quiet < 2;)
                {
                    quiet = client->iopubQueueSize() > 0 ? 0 : quiet + 1;
                    drainIopub();
                    if (quiet == 1) client->waitForActivity(std::chrono::milliseconds(5));
                }
                drainReplyChannels();

                // stopSession()/restartSession() flag expectingExit before
                // sending the kernel its shutdown_request, so an orderly
                // protocol-driven exit isn't misreported as a crash.
                if (!session->expectingExit)
                {
                    session->status = SessionStatus::Crashed;
                    std::string why;
                    {
                        std::lock_guard<std::mutex> lock(session->endedMutex);
                        why = session->endedWhy;
                    }
                    session->emitKernelExit(why.empty() ? "kernel process exited unexpectedly (" + session->process->describeStatus() + ")" : why);
                }
                session->polling = false;
                break;
            }

            // Woken by the next message (a reply, output) -- not a sleep, which
            // Windows rounds up to its 15.6 ms timer tick: that was the floor of
            // every request, a trivial cell's included. The timeout is for the
            // exit check above.
            client->waitForActivity(std::chrono::milliseconds(5));
        }
    }

    std::shared_ptr<Session> SessionRegistry::getSession(const std::string& id)
    {
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        auto it = m_sessions.find(id);
        return it == m_sessions.end() ? nullptr : it->second;
    }

    json sessionToJson(const Session& session)
    {
        json heartbeat = nullptr;
        if (session.client)
        {
            const adrastea::HeartbeatStatus hb = session.client->heartbeatStatus();
            heartbeat = {
                { "hasPong", hb.hasPong },
                { "rttMs", hb.rttMs },
                { "sinceLastPongMs", hb.sinceLastPongMs },
                { "misses", hb.misses }
            };
        }
        json result = {
            { "heartbeat", heartbeat },
            { "sessionId", session.id },
            { "status", toString(session.status.load()) },
            // What the kernel says it is doing ("idle", "busy", "starting"), and how many clients are attached
            { "executionState", session.hub->executionState() },
            { "connections", session.hub->subscriberCount() },
            { "kernelType", session.options.kernelType },
            { "workingDirectory", session.options.workingDirectory },
            { "pid", session.process ? session.process->pid() : 0 },
            // What it was started with -- a client reconnecting to this
            // supervisor rebuilds its Session from these.
            { "options", {
                { "kernelType", session.options.kernelType },
                { "rHome", session.options.rHome },
                { "rPath", session.options.rPath },
                { "rLibs", session.options.rLibs },
                { "pandocPath", session.options.pandocPath },
                { "pythonHome", session.options.pythonHome },
                { "pythonPath", session.options.pythonPath },
                { "venvPath", session.options.venvPath },
                { "stataHome", session.options.stataHome },
                { "stataEdition", session.options.stataEdition },
                { "arkPath", session.options.arkPath },
                { "kernelName", session.options.kernelName },
                { "kernelArgv", session.options.kernelArgv },
                { "kernelEnv", session.options.kernelEnv },
                { "kernelInterruptMode", session.options.kernelInterruptMode },
                { "workingDirectory", session.options.workingDirectory }
            } }
        };
        if (!session.options.owner.empty()) result["owner"] = session.options.owner;
        if (!session.options.app.empty()) result["app"] = session.options.app;
        if (const SessionLimits& limits = session.options.limits; limits.memoryMb > 0 || limits.runningSeconds > 0)
        {
            result["options"]["limits"] = json::object();
            if (limits.memoryMb > 0) result["options"]["limits"]["memoryMb"] = limits.memoryMb;
            if (limits.runningSeconds > 0) result["options"]["limits"]["runningSeconds"] = limits.runningSeconds;
        }
        std::optional<std::uint64_t> mem = session.process ? session.process->memoryUsageBytes() : std::nullopt;
        result["memoryBytes"] = mem.has_value() ? json(mem.value()) : json(nullptr);
        return result;
    }

    std::vector<std::shared_ptr<Session>> SessionRegistry::sessions()
    {
        std::lock_guard<std::mutex> lock(m_sessionsMutex);
        std::vector<std::shared_ptr<Session>> result;
        for (auto& [id, session] : m_sessions)
        {
            if (session->options.role == SessionRole::User) result.push_back(session);
        }
        return result;
    }

    bool SessionRegistry::anyBusy()
    {
        for (const auto& session : sessions())
        {
            if (session->status == SessionStatus::Ready && session->hub->executionState() == "busy") return true;
        }
        return false;
    }

    json SessionRegistry::listSessions()
    {
        json result = json::array();
        for (const auto& session : sessions())
        {
            result.push_back(sessionToJson(*session));
        }
        return result;
    }

    bool SessionRegistry::sendExecute(const std::string& sessionId, const std::string& msgId, const std::string& code, const json& options,
                                      SessionHub::SubscriberId client, const std::function<bool()>& giveUp, bool onlyLooks)
    {
        // Same per-id lock stopSession()/restartSession() hold for their
        // entire duration -- without it, this could grab a session's
        // ClientZmq and call sendOnShell() on it concurrently with another
        // thread's stopChannels()/kill() tearing that same client down for
        // a stop or restart, a genuine data race on shared ZMQ socket
        // state, not just a stale-pointer issue (the shared_ptr keeps the
        // Session object alive either way). Acquiring the lock *before*
        // getSession() (not just wrapping the send) also means a call that
        // arrives mid-restart waits for the restart to finish and then
        // operates on whichever session is actually live afterward, rather
        // than risking a stale pointer to the one being replaced.
        const auto opLock = lockSession(sessionId, giveUp);
        if (!opLock) return false;

        auto session = getSession(sessionId);
        if (!session || !session->client)
        {
            return false;
        }

        json header = adrastea::makeHeader("execute_request", "client_user", sessionId);
        header["msg_id"] = msgId;

        json content = {
            { "code", code },
            { "silent", options.value("silent", false) },
            { "store_history", options.value("storeHistory", true) },
            { "user_expressions", options.contains("userExpressions") && options["userExpressions"].is_object()
                                      ? options["userExpressions"] : json::object() },
            { "allow_stdin", options.value("allowStdin", false) },
            { "stop_on_error", options.value("stopOnError", false) }
        };

        if (!onlyLooks) session->variables->changed();
        noteExecution(*session, msgId, content, client);
        adrastea::Message req({ "client_id" }, header, json::object(), json::object(), content, adrastea::buffer_sequence());
        session->client->sendOnShell(std::move(req));
        return true;
    }

    void SessionRegistry::noteExecution(Session& session, const std::string& msgId, json& content, SessionHub::SubscriberId client)
    {
        if (session.options.role != SessionRole::User)
        {
            session.hub->expectReply(msgId, client);
            return;
        }
        const bool isR = session.options.kernelType == "r";
        const std::string code = content.contains("code") && content["code"].is_string() ? content["code"].get<std::string>() : "";
        session.cells->started(msgId, isR ? analyzeR(code) : RCodeFacts());

        // (without code nothing changes: it is a question to the kernel)
        const bool asked = isR && !code.empty();
        bool ours = false;
        if (asked)
        {
            json& expressions = content["user_expressions"];
            if (!expressions.is_object()) expressions = json::object();
            ours = expressions.emplace(kRStateKey, kRStateExpression).second; // else an older client's, which it reads itself
            if (session.options.busyHelper && m_useBusyHelpers && !content.value("silent", false)) m_busyHelpers->cellStarted(session, msgId);
        }
        session.hub->expectReply(msgId, client, [cells = session.cells, msgId, asked, ours](const RelayedMessage& reply) -> std::optional<json> {
            cells->finished(msgId, asked ? stateFromReply(reply.content()) : std::nullopt);
            if (!ours || !reply.content().contains("user_expressions")) return std::nullopt;
            json without = reply.content();
            if (without["user_expressions"].is_object()) without["user_expressions"].erase(kRStateKey);
            return without;
        });
    }

    bool SessionRegistry::answerForBusy(Session& session, const json& header, const json& content, SessionHub::SubscriberId client, bool waitForCell)
    {
        const std::string type = header.value("msg_type", "");
        const std::string& kernel = session.options.kernelType;
        // (Python's kernel answers these while a cell runs)
        if ((type != "complete_request" && type != "inspect_request") || session.options.role != SessionRole::User ||
            kernel == "python" || !session.cells->any()) return false;
        if (kernel == "r" && session.options.busyHelper && m_useBusyHelpers)
        {
            m_busyHelpers->answer(session, header, content, client, waitForCell);
            return true;
        }
        if (waitForCell) return false;
        sayBusy(*session.hub, session.id, header, content, client);
        return true;
    }

    bool SessionRegistry::passOn(const std::string& sessionId, json header, json content, SessionHub::SubscriberId client)
    {
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(sessionId));
        auto session = getSession(sessionId);
        if (!session || !session->client) return false;

        SessionHub::OnReply onReply;
        if (session->options.kernelType == "r" && header.value("msg_type", "") == "complete_request")
        {
            // R's completer knows only what exists in the session; names defined earlier in the code being typed
            // (not run yet) come from reading it.
            onReply = [request = content](const RelayedMessage& reply) -> std::optional<json> {
                const json& code = request.value("code", json());
                if (!code.is_string() || !reply.content().is_object() || reply.content().value("status", "") != "ok") return std::nullopt;
                const std::string text = code.get<std::string>();
                return withNames(reply.content(), text, request.value("cursor_pos", std::size_t(0)), analyzeR(text).defines);
            };
        }
        session->hub->expectReply(header.value("msg_id", ""), client, std::move(onReply));
        session->client->sendOnShell(adrastea::Message({ "client_id" }, std::move(header), json::object(), json::object(), std::move(content), adrastea::buffer_sequence()));
        return true;
    }

    void SessionRegistry::interruptBySignal(Session& session, const json& requestHeader)
    {
        const bool interrupted = session.process && session.process->interrupt();
        json content = interrupted
            ? json{ { "status", "ok" } }
            : json{ { "status", "error" }, { "ename", "InterruptFailed" }, { "evalue", "the kernel process could not be interrupted" } };
        session.hub->publish({ "control", "interrupt_reply", std::make_shared<const adrastea::Message>(
            adrastea::Message::guid_list{}, adrastea::makeHeader("interrupt_reply", "themisto", session.id), requestHeader,
            json::object(), std::move(content), adrastea::buffer_sequence()) });
    }

    bool SessionRegistry::sendMessage(const std::string& sessionId, KernelRequest request, SessionHub::SubscriberId client)
    {
        // The same lock as sendExecute(), for the same reason.
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(sessionId));

        auto session = getSession(sessionId);
        if (!session || !session->client || !request.header.is_object())
        {
            return false;
        }
        const std::string msgId = request.header.value("msg_id", "");
        const std::string type = request.header.value("msg_type", "");
        if (!kOnlyLook.contains(type)) session->variables->changed();
        if (type == "complete_request" || type == "inspect_request")
        {
            return answerForBusy(*session, request.header, request.content, client, true) ||
                   passOn(sessionId, std::move(request.header), std::move(request.content), client);
        }
        if (type == "execute_request" && request.content.is_object()) noteExecution(*session, msgId, request.content, client);
        else if (type.ends_with("_request")) session->hub->expectReply(msgId, client);

        if (type == "interrupt_request" && session->options.kernelType == "jupyter" && session->options.kernelInterruptMode != "message")
        {
            interruptBySignal(*session, request.header);
            return true;
        }

        adrastea::Message message({ "client_id" }, std::move(request.header), std::move(request.parentHeader), std::move(request.metadata),
                                  std::move(request.content), std::move(request.buffers));
        if (request.channel == "shell") session->client->sendOnShell(std::move(message));
        else if (request.channel == "control") session->client->sendOnControl(std::move(message));
        else if (request.channel == "stdin") session->client->sendOnStdin(std::move(message));
        else return false;
        return true;
    }

    bool SessionRegistry::sendRequest(const std::string& sessionId, const std::string& channel, const std::string& msgType,
                                      const std::string& msgId, const json& content, std::string& error,
                                      SessionHub::SubscriberId client, bool waitForCell)
    {
        static const std::set<std::string> kShellRequests = {
            "complete_request", "inspect_request", "is_complete_request", "kernel_info_request",
            "history_request", "comm_info_request", "comm_open", "comm_msg", "comm_close"
        };
        static const std::set<std::string> kControlRequests = { "interrupt_request", "debug_request" };

        const bool onShell = channel == "shell";
        const bool onControl = channel == "control";
        if ((!onShell && !onControl) ||
            (onShell && kShellRequests.count(msgType) == 0) ||
            (onControl && kControlRequests.count(msgType) == 0))
        {
            error = "'" + msgType + "' is not an allowed request on the '" + channel + "' channel";
            return false;
        }

        // Same per-id lock stopSession()/restartSession() hold for their
        // entire duration: without it this could call sendOnShell() on a
        // ClientZmq another thread is tearing down for a stop/restart.
        // Taken before getSession() so a call arriving mid-restart waits and
        // then targets whichever session is live afterwards.
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(sessionId));

        auto session = getSession(sessionId);
        if (!session || !session->client)
        {
            error = "session not found";
            return false;
        }

        json header = adrastea::makeHeader(msgType, "client_user", sessionId);
        header["msg_id"] = msgId;
        if (msgType == "complete_request" || msgType == "inspect_request")
        {
            const json request = content.is_object() ? content : json::object();
            return answerForBusy(*session, header, request, client, waitForCell) || passOn(sessionId, header, request, client);
        }
        if (!kOnlyLook.contains(msgType)) session->variables->changed();
        // (a comm_* message has no reply)
        if (msgType.ends_with("_request")) session->hub->expectReply(msgId, client);

        // A Jupyter kernel interrupted by signal: the supervisor interrupts the
        // process itself, and answers for it (the kernel sends no reply)
        if (msgType == "interrupt_request" && session->options.kernelType == "jupyter" && session->options.kernelInterruptMode != "message")
        {
            interruptBySignal(*session, header);
            return true;
        }

        adrastea::Message req({ "client_id" }, header, json::object(), json::object(),
                              content.is_object() ? content : json::object(), adrastea::buffer_sequence());
        if (onControl)
        {
            session->client->sendOnControl(std::move(req));
        }
        else
        {
            session->client->sendOnShell(std::move(req));
        }
        return true;
    }

    bool SessionRegistry::sendHistory(const std::string& sessionId, const std::string& msgId, const json& options)
    {
        // Matches the real Jupyter history_request spec (KernelCore::
        // historyRequest() -> HistoryManager::processRequest()) -- "tail"
        // (n most recent) by default, since that's what a client
        // reconnecting to an already-running kernel actually wants ("what
        // did this kernel already run"), not a full-range dump.
        json content = {
            { "hist_access_type", options.value("histAccessType", std::string("tail")) },
            { "output", options.value("output", false) },
            { "raw", options.value("raw", true) },
            { "n", options.value("n", 100) }
        };
        for (const char* key : { "session", "start", "stop", "pattern", "unique" })
        {
            if (options.contains(key)) content[key] = options[key];
        }

        std::string error;
        return sendRequest(sessionId, "shell", "history_request", msgId, content, error);
    }

    bool SessionRegistry::sendInterrupt(const std::string& sessionId, const std::string& msgId, const std::function<bool()>& giveUp)
    {
        const auto opLock = lockSession(sessionId, giveUp);
        if (!opLock) return false;
        std::string error;
        return sendRequest(sessionId, "control", "interrupt_request", msgId, json::object(), error);
    }
    bool SessionRegistry::sendInputReply(const std::string& sessionId, const std::string& value)
    {
        // Same reasoning as sendExecute()/sendInterrupt() above.
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(sessionId));

        auto session = getSession(sessionId);
        if (!session || !session->client)
        {
            return false;
        }

        // dispatchStdin() (kernel_core.cpp) only ever reads content.value(
        // "value", ...) -- it doesn't correlate against parent_header, since
        // ServerZmqImpl::sendStdin() already blocks the kernel's one
        // execution thread on this exact reply, so there's never more than
        // one outstanding input_request for a session to answer.
        json header = adrastea::makeHeader("input_reply", "client_user", sessionId);
        json content = { { "value", value } };

        adrastea::Message req({ "client_id" }, header, json::object(), json::object(), std::move(content), adrastea::buffer_sequence());
        session->client->sendOnStdin(std::move(req));
        return true;
    }

    bool SessionRegistry::stopSession(const std::string& id, bool restart)
    {
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(id));

        auto session = getSession(id);
        if (!session)
        {
            return false;
        }

        // Only ask a kernel that is actually there: a crashed one can never
        // answer, and sending to it just queues a message against a dead
        // peer.
        const bool wasAlive = session->process && session->process->isAlive();

        if (wasAlive && session->client)
        {
            // From here the process exiting is expected -- pollLoop()'s
            // OS-level watchdog must not report it as a crash.
            session->expectingExit = true;
            session->answeredShutdown = false;

            json shutHeader = adrastea::makeHeader("shutdown_request", "client_user", id);
            json shutContent = { { "restart", restart } };
            adrastea::Message shutReq({ "client_id" }, shutHeader, json::object(), json::object(), shutContent, adrastea::buffer_sequence());
            session->client->sendOnControl(std::move(shutReq));
        }

        // The poll thread is deliberately left RUNNING for the grace window:
        // it is what relays the kernel's shutdown_reply (control) and its
        // iopub "shutdown" message to the client -- previously it was
        // stopped first and both were silently lost, so a stop/restart
        // never actually surfaced the protocol's own reply. It exits by
        // itself once it observes the process gone (pollLoop()), after a
        // final drain.
        //
        // Graceful-then-force: give the kernel up to 2s to exit cleanly
        // after shutdown_request before force-killing it. A session blocked
        // inside e.g. shiny::runApp() never gets to process the request
        // (the interpreter thread is stuck), so force-kill after the grace
        // window is the normal path for it, not a sign anything's wrong.
        // A kernel that answered the request is ending on its own (saving, closing what it had open): it gets
        // up to 10 s more; one that did not answer within 2 s is stuck and gets no more.
        const auto asked = std::chrono::steady_clock::now();
        while (session->process && session->process->isAlive() &&
               std::chrono::steady_clock::now() - asked < std::chrono::seconds(session->answeredShutdown ? 12 : 2))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        // Stop and join the poll thread *before* tearing down the client:
        // pollLoop() calls the client's receive functions concurrently from
        // its own thread, so calling client->stopChannels() first raced the
        // two and hung (found via test/session_registry_test.cpp).
        session->polling = false;
        if (session->pollThread.joinable())
        {
            session->pollThread.join();
        }

        if (session->client)
        {
            session->client->stopChannels();
        }

        if (session->process && session->process->isAlive())
        {
            session->process->kill();
        }

        // On its way back: it stays listed, and its clients can come and go,
        // until restartSession() puts the new one in its place.
        if (restart)
        {
            session->status = SessionStatus::Starting;
            return true;
        }

        session->status = SessionStatus::Stopped;
        // A stopped session is permanently terminal -- unlike Crashed, it
        // can never come back (Session.restart() on the TS side refuses
        // outright once a session has been stopped; this is that same rule
        // enforced here too, not just trusted to the client). Nothing is
        // ever going to reference this id again, so there's no reason to
        // keep its ZMQ context (with its own IO threads), ClientZmq, and
        // KernelProcess alive for the rest of this themisto process's
        // lifetime -- unlike the "deliberately never erased" reasoning for
        // m_sessionOperationLocks (below), which is about giving every
        // caller for a given id the same canonical mutex OBJECT (erasing
        // and later recreating one under the same id would let two callers
        // each hold a *different* mutex while believing they have mutual
        // exclusion), Session objects have no such identity requirement --
        // erasing this map's own reference is safe under ordinary
        // shared_ptr semantics: anything still concurrently holding its own
        // copy (e.g. an in-flight WS ConnectionState) keeps the object
        // alive exactly as long as it needs it, then it's destroyed
        // normally once dropped, no dangling pointer possible.
        {
            std::lock_guard<std::mutex> lock(m_sessionsMutex);
            m_sessions.erase(id);
        }
        // Whoever else is attached learns it now, not from its next request.
        session->hub->notify(SessionEvent::Stopped, "the session was stopped");
        if (session->queue) session->queue->close();

        return true;
    }

    std::string SessionRegistry::restartSession(const std::string& id, std::string& error,
                                                 std::optional<SessionOptions> newOptions)
    {
        // Held for the *entire* stop-old/spawn-new sequence, not just the
        // map mutation below -- a second restartSession() call for this
        // same id (e.g. a user clicking "Restart" again before this one's
        // ~2-5s cycle finishes) blocks here until this one is completely
        // done, rather than the two racing to each stop-and-replace the
        // session independently. stopSession() re-enters this same
        // recursive_mutex from this same thread, which is fine.
        std::lock_guard<std::recursive_mutex> opLock(*getSessionOperationLock(id));

        auto session = getSession(id);
        if (!session)
        {
            error = "session not found";
            return std::string();
        }

        // A different rHome here (switching R versions/installations) is
        // exactly what lets a caller do that for an existing session in
        // place -- same session id, same WS URL -- instead of having to
        // stop this session and create a brand new one just to pick a
        // different R.
        SessionOptions options = newOptions.has_value() ? *newOptions : session->options;
        options.owner = session->options.owner;
        options.app = session->options.app;
        options.limits = options.limits.within(session->options.limits); // a restart is no way around them
        stopSession(id, true);

        session->hub->notify(SessionEvent::KernelRestarting, "");
        const std::string restarted = createSessionWithId(id, options, error, *session);
        if (restarted.empty())
        {
            {
                std::lock_guard<std::mutex> lock(m_sessionsMutex);
                m_sessions.erase(id);
            }
            session->hub->notify(SessionEvent::Stopped, "the kernel could not be restarted: " + error);
            if (session->queue) session->queue->close();
        }
        else session->hub->notify(SessionEvent::KernelRestarted, "");
        return restarted;
    }
}
