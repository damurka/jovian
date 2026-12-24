#ifndef THEMISTO_SESSION_REGISTRY_HPP
#define THEMISTO_SESSION_REGISTRY_HPP

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "adrastea/context.hpp"
#include "adrastea/json.hpp"

#include "adrastea/transport/client/client_handshake_zmq.hpp"
#include "adrastea/transport/client/client_zmq.hpp"

#include <algorithm>
#include "kernel_process.hpp"
#include "busy_helpers.hpp"
#include "cell_queue.hpp"
#include "history_store.hpp"
#include "jobs.hpp"
#include "kernelspecs.hpp"
#include "library_use.hpp"
#include "session_hub.hpp"

namespace themisto
{
    using json = adrastea::json;

    // Whose a session is. Themisto's own are not listed.
    enum class SessionRole
    {
        User,
        Helper,  // answers while users' R sessions are busy (busy_helpers.hpp)
        Packages, // installs R packages (r_packages.hpp)
        Warm      // waits to be a user's (warm_kernels.hpp)
    };

    // What a session may use; 0: as much as there is.
    struct SessionLimits
    {
        long long memoryMb = 0;       // its kernel's (KernelProcessOptions::memoryLimitBytes)
        long long runningSeconds = 0; // each execution's, whoever sent it; an app started on purpose is not one

        // Neither may be more than `most` says.
        SessionLimits within(const SessionLimits& most) const
        {
            const auto lower = [](long long a, long long b) { return a == 0 ? b : b == 0 ? a : std::min(a, b); };
            return { lower(memoryMb, most.memoryMb), lower(runningSeconds, most.runningSeconds) };
        }
    };

    struct SessionOptions
    {
        SessionRole role = SessionRole::User;
        // Who asked for it (Identity::name).
        std::string owner;
        SessionLimits limits;
        // The app whose process it is (app_host.hpp); empty: none's. It counts as no user's session.
        std::string app;

        // An R session: whether a helper R process answers completion and inspection while it is busy.
        bool busyHelper = true;

        // "r" (default, for every existing caller that predates this field),
        // "python" or "stata" -- selects which kernel executable createSessionWithId()
        // spawns (SessionRegistry::m_kernelExePaths) and which of the two
        // field groups below actually gets used. Not an enum: it round-trips
        // through JSON (http_api.cpp) and a plain string keeps that trivial
        // and keeps SessionRegistry from needing to know about new kernel
        // types beyond adding another map entry.
        std::string kernelType = "r";

        std::string rHome;
        std::string rPath;
        std::string rLibs;
        std::string pandocPath;

        // Carpo (Python) equivalents, mirroring carpo::EnvironmentConfig.
        std::string pythonHome;
        std::string pythonPath;
        std::string venvPath;

        // Callisto (Stata), mirroring callisto::EnvironmentConfig.
        std::string stataHome;
        std::string stataEdition;

        // kernelType "ark": Posit's Ark R kernel, launched the standard
        // Jupyter way; its executable (it is not shipped with Jovian). R comes
        // from rHome.
        std::string arkPath;

        // kernelType "jupyter": any installed Jupyter kernel (IJava, .NET
        // Interactive, IJulia, ipykernel ...), launched the classic way -- a
        // connection file naming ports the supervisor chose, which the kernel
        // binds; no registration handshake. Its kernel.json command, the
        // executable first and resolved by the caller, with "{connection_file}"
        // where the file goes; and the environment kernel.json adds.
        std::vector<std::string> kernelArgv;
        // (and an app's own)
        std::map<std::string, std::string> kernelEnv;
        // How it is interrupted: "message" (an interrupt_request, which it
        // handles) or "signal" (the default, as in Jupyter: an OS signal).
        std::string kernelInterruptMode;

        // The kernel by name, in place of all of the above: an installed
        // kernelspec, or one of Jovian's own (kernelspecs.hpp). Resolved when
        // the session is created, which fills in the others.
        std::string kernelName;

        // Directory the kernel process starts in (empty = the supervisor's own).
        std::string workingDirectory;

        // How many executions can wait for the one running.
        std::size_t queueSize = CellQueue::kDefaultSize;
    };

    enum class SessionStatus
    {
        Starting,
        Ready,
        Stopped,
        Crashed
    };

    std::string toString(SessionStatus status);

    // From the body of a request for one. Throws when a field isn't of its type.
    SessionOptions sessionOptionsFrom(const json& body);

    // The libraryKey() of what a session loads its packages from: an R session's first library (which it installs
    // into), a Python session's virtual environment; "" for any other.
    std::string libraryOf(const SessionOptions& options);

    class Session;

    // The one, shared "what does a session look like over HTTP" JSON
    // shape -- used by both SessionRegistry::listSessions() and
    // http_api.cpp's single-session GET, so the two can't drift out of
    // sync (they briefly had: the single-session route was missing
    // kernelType for a while after listSessions() already had it).
    // pid/memoryBytes are best-effort (KernelProcess::pid()/
    // memoryUsageBytes()) -- 0/omitted if the process isn't running or
    // memory reporting isn't implemented for this platform.
    json sessionToJson(const Session& session);

    // What of a session lasts when its kernel is restarted: its clients stay connected.
    struct Lasting
    {
        std::shared_ptr<SessionHub> hub = std::make_shared<SessionHub>();
        // What clients asked it to run, and what came of it. Not in Themisto's own sessions, which nobody is a client of.
        std::shared_ptr<CellQueue> queue;
        std::shared_ptr<ExecutionHistory> history;
        // What was asked for over HTTP.
        std::shared_ptr<Jobs> jobs;
    };

    // The last list of a session's variables, for as long as nothing can have changed them: until the kernel is sent
    // anything that may. Not kept at all when the kernel said that something runs in it by itself (a thread, a Shiny
    // or `later` callback).
    class RememberedVariables
    {
    public:
        void changed()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            ++m_changes;
            m_list.reset();
        }
        // What to give with a list that is asked for now.
        std::uint64_t mark() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_changes;
        }
        void remember(std::uint64_t mark, const std::string& list)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (mark == m_changes) m_list = list;
        }
        std::optional<std::string> list() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_list;
        }

    private:
        mutable std::mutex m_mutex;
        std::uint64_t m_changes = 0;
        std::optional<std::string> m_list;
    };

    // One kernel session: the spawned kernel process plus the ZMQ client
    // connected to it. What the kernel sends is published to `hub`, which
    // every attached WebSocket client is subscribed to.
    class Session : public Lasting
    {
    public:
        std::string id;
        SessionOptions options;
        std::unique_ptr<KernelProcess> process;
        std::unique_ptr<adrastea::Context> zmqContext;
        std::unique_ptr<adrastea::ClientZmq> client;
        std::atomic<SessionStatus> status{ SessionStatus::Starting };

        // The cells it is running.
        std::shared_ptr<RunningCells> cells = std::make_shared<RunningCells>();
        std::shared_ptr<RememberedVariables> variables = std::make_shared<RememberedVariables>();

        std::atomic<bool> polling{ false };
        std::thread pollThread;

        // Set by stopSession()/restartSession() right before they send the
        // kernel a shutdown_request: from then on the process exiting is
        // exactly what's supposed to happen, so pollLoop()'s OS-level
        // liveness watchdog must not report it as a crash (it would emit a
        // spurious kernelExit and flip the status to Crashed for a perfectly
        // orderly, protocol-driven shutdown).
        std::atomic<bool> expectingExit{ false };
        // Whether the kernel answered the shutdown_request: it is then given more time to end (stopSession())
        std::atomic<bool> answeredShutdown{ false };
        // Set before Themisto ends the process itself: why. For pollLoop() to tell.
        std::mutex endedMutex;
        std::string endedWhy;

        // kernelType "jupyter": the connection file the kernel was started
        // with, removed when the session goes (empty for the others).
        std::filesystem::path connectionFile;

        // The msg_id of what answers() asked, "" when it didn't.
        std::string firstRequest;

        ~Session();

        void emitKernelExit(const std::string& reason) { hub->notify(SessionEvent::KernelExited, reason); }
    };

    // A Jupyter message as a client wrote it, to be passed on to the kernel.
    struct KernelRequest
    {
        std::string channel; // "shell", "control" or "stdin"
        json header;
        json parentHeader = json::object();
        json metadata = json::object();
        json content = json::object();
        adrastea::buffer_sequence buffers;
    };

    class WarmKernels;

    class SessionRegistry
    {
    public:
        // kernelExePaths maps SessionOptions::kernelType ("r", "python",
        // "stata") to the executable to spawn for that type -- main.cpp
        // discovers elara, carpo and callisto as siblings and builds this map
        // once at startup.
        // A type with no entry (or one whose file doesn't exist -- carpo
        // isn't built by default, see JOVIAN_BUILD_CARPO) fails the
        // individual createSession() call for that type with a clear error
        // rather than the whole supervisor refusing to start.
        SessionRegistry(std::map<std::string, std::string> kernelExePaths, std::string registrationIp,
                        std::size_t replayBytes = SessionHub::kDefaultReplayBytes);
        ~SessionRegistry();

        // Binds the shared registration listener. Must be called once
        // before any createSession(). Returns the bound registration port.
        std::string startRegistrationListener();

        // Blocks until the spawned kernel registers (or times out); before that, for as long as an install replaces
        // packages in its library or environment.
        // `cancelled`: whether nobody waits for it any more, asked during that wait.
        std::string createSession(SessionOptions options, std::string& error, const std::function<bool()>& cancelled = {});

        std::shared_ptr<Session> getSession(const std::string& id);
        // The users' sessions.
        json listSessions();
        std::vector<std::shared_ptr<Session>> sessions();

        // On the way out: ends every wait, then every session, Themisto's own too.
        void stopAll();
        bool stopping() const { return m_stopping; }

        LibraryUse& libraryUse() { return m_libraryUse; }
        // Whether busy R sessions are answered for at all (they are, unless this says not).
        void useBusyHelpers(bool use) { m_useBusyHelpers = use; }
        BusyHelpers& busyHelpers() { return *m_busyHelpers; }

        // What every user's session is held to, and how many each user may have (0: any number). Before the first.
        void setLimits(const SessionLimits& each, std::size_t perUser)
        {
            m_limits = each;
            m_maxPerUser = perUser;
        }
        // Whether createSession()'s `error` says that the user has as many as they may.
        static bool isLimit(const std::string& error);

        // Has `count` kernels started ahead of the sessions that will use them. After startRegistrationListener().
        void keepWarm(std::size_t count);
        // For WarmKernels: makes the kernel it kept a user's session with these options, in its working directory.
        // False when that can't be done.
        bool handOver(const std::string& id, const SessionOptions& options, const std::function<bool()>& cancelled);
        // An install is about to replace packages there: see WarmKernels::stopOn().
        void stopWarmOn(const std::string& library);
        // Fills in what options.kernelName stands for, the R, Python, Stata or Ark a session needs and did not name, and
        // the limits. False when there is no such kernel.
        bool resolve(SessionOptions& options);

        // Where sessions' histories are kept on disk; before the first of them. None: they are not.
        void keepHistoryIn(std::shared_ptr<HistoryStore> store) { m_historyStore = std::move(store); }
        const std::shared_ptr<HistoryStore>& historyStore() const { return m_historyStore; }

        // The kernels that can be started by name (SessionOptions::kernelName).
        KernelSpecs& kernelSpecs() { return m_kernelSpecs; }

        // Whether any kernel is running code.
        bool anyBusy();

        // Sends the kernel a real shutdown_request (content.restart = the
        // `restart` argument, so the shutdown_reply it sends back reports
        // what was actually asked for), relays its reply, and force-kills
        // only if it doesn't exit on its own within a short grace period.
        // restartSession() calls this with restart=true.
        bool stopSession(const std::string& id, bool restart = false);

        // Replaces the kernel process under the same session id, same as a
        // no-argument restart, but if `newOptions` is given (e.g. a
        // different rHome -- switching R versions) it's used in place of
        // the session's original options instead of reusing them. This is
        // what lets a client switch R installations for an existing
        // session/notebook connection without tearing it down and creating
        // a brand new one (a different session id, WS URL, etc.) just to
        // pick a different R version.
        std::string restartSession(const std::string& id, std::string& error,
                                    std::optional<SessionOptions> newOptions = std::nullopt);

        // `client` (here and below): the subscriber the reply is for; 0 for everyone. `onlyLooks`: it changes nothing in
        // the session, which is Themisto's own to say.
        bool sendExecute(const std::string& sessionId, const std::string& msgId, const std::string& code, const json& options,
                         SessionHub::SubscriberId client = 0, const std::function<bool()>& giveUp = {}, bool onlyLooks = false);

        // Runs `work` on a thread of its own, which is waited for on the way out: it must end once stopping().
        void inBackground(std::function<void()> work);

        // A message from a client that speaks Jupyter's own protocol, passed
        // on as it is, whatever its type. False when it can't be sent.
        bool sendMessage(const std::string& sessionId, KernelRequest request, SessionHub::SubscriberId client);

        // Generic client -> kernel request over the shell or control channel,
        // for every Jupyter request type that has a plain request/reply (or,
        // for comms, fire-and-forget) shape: complete_request,
        // inspect_request, is_complete_request, kernel_info_request,
        // history_request, comm_info_request, comm_open, comm_msg,
        // comm_close (shell) and interrupt_request (control). Replies come
        // back through pollLoop()'s relay, correlated by `msgId`.
        //
        // Deliberately a whitelist, not a passthrough: execute_request has
        // its own entry point (sendExecute: it owns store_history/
        // allow_stdin/... semantics), input_reply has its own (the stdin
        // channel), and shutdown_request is a lifecycle operation that
        // belongs to stopSession()/restartSession() -- a client sending one
        // raw would kill the kernel behind the supervisor's back. Returns
        // false with `error` set for an unknown session, a type that isn't
        // allowed on that channel, or a session with no live client.
        bool sendRequest(const std::string& sessionId, const std::string& channel, const std::string& msgType,
                         const std::string& msgId, const json& content, std::string& error,
                         SessionHub::SubscriberId client = 0, bool waitForCell = true);

        // A complete_request or inspect_request to the kernel itself, busy or not. False when it can't be sent.
        bool passOn(const std::string& sessionId, json header, json content, SessionHub::SubscriberId client);

        bool sendInterrupt(const std::string& sessionId, const std::string& msgId, const std::function<bool()>& giveUp = {});

        // Sends a real Jupyter history_request on the shell channel --
        // KernelCore::historyRequest() (kernel_core.cpp) already handles it
        // and replies with a genuine history_reply; this was simply never
        // reachable from anywhere outside a raw Jupyter client connecting
        // directly to the kernel's own ZMQ ports until now. `options` may
        // carry histAccessType ("tail"/"range"/"search", default "tail"),
        // output, raw, n, session, start, stop, pattern, unique -- see
        // HistoryManager::processRequest()'s own field reads for the exact
        // per-access-type set. Reply is relayed like any other shell
        // message (ws_relay.cpp/SessionRegistry::pollLoop()'s existing
        // receiveOnShell() polling), not returned synchronously here.
        bool sendHistory(const std::string& sessionId, const std::string& msgId, const json& options);

        // Answers a real, currently-blocked input_request from this
        // session's kernel (R's readline()/Python's input(), see
        // adrastea::blockingInputRequest()) -- the one thing that actually
        // unblocks it, since ServerZmqImpl::sendStdin() (kernel side) is a
        // genuine blocking ZMQ recv waiting for exactly this.
        bool sendInputReply(const std::string& sessionId, const std::string& value);

    private:
        std::string createSessionWithId(const std::string& id, SessionOptions options, std::string& error,
                                        Lasting lasting);
        Lasting newLasting(const std::string& id, const SessionOptions& options);
        // From its first execution on, if histories are kept.
        void keepHistory(const std::string& id);
        // Fills in what options.kernelName stands for; false (and `error`) when there is no such kernel.
        bool resolveKernelName(SessionOptions& options, std::string& error);
        // Fills in the R, Python, Stata or Ark a session needs and did not name. What isn't found stays empty: the
        // kernel says what it could not find.
        void findMissingRuntimes(SessionOptions& options);
        // An execute_request on its way to the kernel: notes that it runs, and has an R kernel say at its end what it
        // has attached and defined (one more user expression, taken out of the reply again).
        void noteExecution(Session& session, const std::string& msgId, json& content, SessionHub::SubscriberId client);
        // Answers a complete_request or inspect_request that the busy kernel can't. False when it is the kernel's to answer.
        bool answerForBusy(Session& session, const json& header, const json& content, SessionHub::SubscriberId client, bool waitForCell);
        // Interrupts the process of a kernel that takes a signal, and answers `requestHeader` for it.
        void interruptBySignal(Session& session, const json& requestHeader);

        // kernelType "jupyter": writes the connection file (five free ports, a
        // fresh key), starts the kernel's own command with it, and returns the
        // configuration to connect with -- the kernel binds those ports itself.
        adrastea::KernelConfiguration startJupyterKernel(Session& session, const SessionOptions& options, KernelProcessOptions procOptions);

        // Asks the kernel what it is, and waits for its answer: false when it ends first, or in the end.
        static bool answers(Session& session, std::chrono::milliseconds timeout);

        // Serializes every stop/restart operation targeting a given session
        // id against every other one targeting the *same* id (a fresh id
        // from createSession() never collides with anything, so that path
        // doesn't need this). Without it, two overlapping restart calls for
        // the same id (e.g. a user clicking "Restart" again before the
        // first click's ~2-5s cycle finishes -- confirmed via a real repro,
        // not hypothetical) each independently stop-the-old/spawn-a-new
        // kernel and race to write m_sessions[id], leaving the loser's
        // freshly spawned kernel process orphaned outside the map with
        // nothing left to ever stop it, plus a corrupted/truncated HTTP
        // response for whichever request lost the race. A std::recursive_
        // mutex because restartSession() calls stopSession() on the same
        // id from the same thread while already holding this lock.
        std::shared_ptr<std::recursive_mutex> getSessionOperationLock(const std::string& id);
        // Holds it; or doesn't, `giveUp()` having said so first (asked while it waits, and once it has it).
        std::unique_lock<std::recursive_mutex> lockSession(const std::string& id, const std::function<bool()>& giveUp);
        // Ends what runs longer than its session's limit and is not in the queue's hands, or won't be interrupted.
        void watchRunning();
        void startPolling(const std::shared_ptr<Session>& session);
        // Raw pointer, deliberately not shared_ptr: the poll thread must not
        // hold a strong reference to the Session it's polling, or the
        // Session's own destructor (which joins this thread) could never
        // run -- ~Session() runs once the last shared_ptr copy is dropped,
        // but this thread would still be holding one, so it would wait
        // forever for a join that can't start. The thread only ever runs
        // while the session is alive: Session::~Session() joins it before
        // any member teardown happens, and startPolling() is only called
        // while the session is (transitively) kept alive by m_sessions.
        void pollLoop(Session* session);

        std::atomic<bool> m_stopping{ false };
        std::atomic<bool> m_useBusyHelpers{ true };
        std::shared_ptr<HistoryStore> m_historyStore;
        SessionLimits m_limits;
        std::size_t m_maxPerUser = 0;
        std::map<std::string, std::size_t> m_starting; // users' sessions on their way, by owner; m_sessionsMutex's
        std::once_flag m_watching;
        LibraryUse m_libraryUse;
        std::map<std::string, std::string> m_kernelExePaths;
        KernelSpecs m_kernelSpecs;
        const std::size_t m_replayBytes;
        std::string m_registrationIp;
        std::string m_registrationPort;
        std::string m_registrationKey;

        std::unique_ptr<adrastea::Context> m_registrationContext;
        std::unique_ptr<adrastea::ClientHandshakeZmq> m_registrationListener;
        std::mutex m_registrationMutex;

        std::mutex m_sessionsMutex;
        std::map<std::string, std::shared_ptr<Session>> m_sessions;

        // Deliberately never erased once created for a given id -- a
        // supervisor process's lifetime and the number of distinct session
        // ids it ever sees are both small/local-dev-scale, so trading a
        // tiny amount of unbounded (but bounded-by-actual-usage) memory for
        // never having to reason about removing a lock while another
        // thread might still be about to use it is the right call here.
        std::mutex m_sessionLocksMutex;
        std::map<std::string, std::shared_ptr<std::recursive_mutex>> m_sessionOperationLocks;

        std::unique_ptr<BusyHelpers> m_busyHelpers;
        std::unique_ptr<WarmKernels> m_warmKernels;

        struct Background
        {
            std::thread thread;
            std::shared_ptr<std::atomic<bool>> done;
        };
        std::mutex m_backgroundMutex;
        std::vector<Background> m_background;
    };
}

#endif
