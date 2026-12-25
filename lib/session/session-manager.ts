import { EventEmitter } from 'events';
import { randomUUID } from 'crypto';
import type {
    BusyRequestOptions,
    CommInfoReplyContent,
    CompleteReplyContent,
    EngineOptions,
    ExecutionHistoryEntry,
    ExecutionOptions,
    ExecutionResult,
    InspectReplyContent,
    InterruptReplyContent,
    IsCompleteReplyContent,
    KernelHistoryEntry,
    KernelHistoryOptions,
    KernelInfoReplyContent,
    LogLevel,
    LoggerFunction,
    LogThreshold,
    DapResponse,
    JobInfo,
    SavedHistory,
    SessionManagerOptions,
    UiRequest,
    SessionStatusInfo,
    ShinyAppHandle,
    SessionVariable,
    TablePage
} from '../types/index.js';
import type { ExecutionState, JupyterMessage } from '../types/messages.js';
import { Logger, defaultLogLevel } from '../utils/logger.js';
import { MessageRouter } from '../messaging/message-router.js';
import { MiddlewareChain } from '../middleware/middleware-chain.js';
import { LoggingMiddleware } from '../middleware/plugins/logging-plugin.js';
import { MetricsMiddleware } from '../middleware/plugins/metrics-plugin.js';
import { StreamHandler } from '../handlers/stream-handler.js';
import { ResultHandler } from '../handlers/result-handler.js';
import { ErrorHandler } from '../handlers/error-handler.js';
import { DisplayHandler } from '../handlers/display-handler.js';
import { SupervisorClient, sessionSocketUrl, supervisorArgs, givenOptions, withUsed, type SessionConnectionInfo, type SupervisorSessionInfo } from './supervisor-client.js';
import { supervisorAnswer, supervisorRequest } from './supervisor-http.js';
import { HistoryCopy, type RecordedExecution } from './history.js';
import { homedir } from 'os';
import { join as joinPath, resolve as resolvePath } from 'path';
import { withAbsolutePaths } from './runtimes.js';
import type { EnsureRPackageOptions, EnsureRPackageRequest, RPackageProgress, RPackageResult } from './r-packages.js';
import { pythonInstallRequest, type PythonPackageOptions, type PythonPackageRequest, type PythonPackageResult } from './python-packages.js';
import { Comm } from './comm.js';
import { Job, listJobs } from './job.js';
import { RSession } from './r-session.js';
import { StataSession } from './stata-session.js';

// Reuses lib/types/engine.ts's ShinyAppHandle instead of declaring a
// second, structurally-identical interface here -- lib/index.ts used to
// re-export this one under a SessionShinyAppHandle alias purely to dodge a
// name collision with `export * from './types/index.js'`; now that this is
// the same binding, the alias is just a second name for the same type.
export type { ShinyAppHandle };

interface WsFrame {
    type: string;
    [key: string]: unknown;
}

// A request() waiting for its reply: settled by the shell/control message
// whose parent_msg_id is the request's id (see Session.settleRequest()).
interface PendingRequest {
    replyType: string;
    resolve: (content: unknown) => void;
    reject: (error: Error) => void;
    timer: ReturnType<typeof setTimeout>;
}

// An execute() whose end the supervisor has yet to tell (an 'executed' frame), and the output that came of it.
interface Run {
    output: JupyterMessage[];
    resolve: (result: ExecutionResult) => void;
    reject: (error: Error) => void;
}

// How an execution ended, as the supervisor says it (site/pages/protocol.md).
interface ExecutedFrame {
    status: 'ok' | 'error' | 'aborted' | 'timeout' | 'failed';
    executionCount?: number;
    userExpressions?: ExecutionResult['userExpressions'];
    error?: string;
}

// The messages that make up ExecutionResult.output
const OUTPUT_TYPES = new Set(['stream', 'execute_result', 'display_data', 'update_display_data', 'clear_output', 'error']);

/** SessionManager.ensureRPackage(), as a session gets it. */
type EnsureR = (request: EnsureRPackageRequest, options: EnsureRPackageOptions) => Promise<RPackageResult>;

const DEFAULT_EXECUTION_TIMEOUT_MS = 30000;
const DEFAULT_REQUEST_TIMEOUT_MS = 10000;

// The same for complete() and inspect() while an R session is busy: a helper R process answers (the supervisor's, see
// native/src/themisto/busy_helpers.hpp), which may have to start first.
const BUSY_R_REQUEST_TIMEOUT_MS = 40000;

/** Metadata key of a complete/inspect reply: 'helper' when a helper R process answered it while the session was busy. */
export const ANSWERED_BY = 'jovian/answered-by';
/** Metadata key of a complete/inspect reply: true when it was not answered because a cell is running and `waitForCell` was false. */
export const KERNEL_BUSY = 'jovian/busy';

// How long stop() waits for the kernel's shutdown_reply after the
// supervisor reports the stop done (it is normally already here by then).
const SHUTDOWN_REPLY_WAIT_MS = 250;

function replyTypeOf(requestType: string): string {
    return requestType.replace(/_request$/, '_reply');
}

/**
 * A session: one kernel, in a process of its own. SessionManager.createSession() gives you one.
 *
 * It is a thin client. The queue, timeouts, interrupts and history are Themisto's (native/src/themisto/cell_queue.hpp),
 * the same for every language. This turns its frames into events and promises. It speaks only HTTP and WebSocket, so it
 * needs no native module and can run anywhere in Electron or VS Code.
 */
export class Session extends EventEmitter {
    private debugSeq = 0;
    private ws: WebSocket | undefined;
    /** While restart() runs: it reconnects, and says so, itself. */
    private restarting = false;
    // Public (not just for this class's own use): callers that need to
    // talk to the supervisor's HTTP API directly for something this class
    // doesn't itself expose (e.g. the playground's PID/memory-usage
    // display, via GET {httpBase}/sessions/{sessionId}) can, instead of
    // needing a new method here for every such diagnostic.
    readonly info: SessionConnectionInfo;
    // The exact options this session was created with -- e.g. so a caller
    // that only has a `Session` handle (not the options it was originally
    // built from) can still answer "what R_HOME/PYTHONHOME is this",
    // without needing its own separate bookkeeping (a real gap: the
    // playground tool used to duplicate this into its own per-session
    // `entry.config` purely because nothing on Session itself exposed it).
    private currentOptions: EngineOptions;
    private readonly supervisor: SupervisorClient;
    private readonly logger: Logger;
    private readonly router: MessageRouter;
    private readonly middleware: MiddlewareChain;
    private readonly runs = new Map<string, Run>();
    private readonly asks = new Map<string, { resolve: (result: any) => void; reject: (error: Error) => void }>();
    /**
     * The options this session is currently running with: what it was
     * created with, updated by any `restart(options)` that changed them.
     */
    get options(): EngineOptions {
        return this.currentOptions;
    }

    /** Whether the session was stopped, or its kernel ended for good. */
    get isStopped(): boolean {
        return this.stopped || this.dead !== undefined;
    }

    private readyPromise: Promise<void>;
    private stopped = false;
    // Why the kernel is gone, when it ended without stop(): its process exited, or the connection to the supervisor
    // was lost. Nothing sent to the session is answered from then on, until restart() starts a new kernel.
    private dead: string | undefined;
    private readonly comms = new Map<string, Comm>();
    private readonly busyRequests = new Set<string>();
    private readonly pendingRequests = new Map<string, PendingRequest>();
    private kernelExecutionState: ExecutionState | undefined;

    // The session manager's R package installer (SessionManager.ensureRPackage()), for installPackages()
    private readonly ensureR: EnsureR | undefined;

    private history = new HistoryCopy();
    // Every message received so far, on its way through the middleware to the events
    private routed: Promise<unknown> = Promise.resolve();

    constructor(
        info: SessionConnectionInfo,
        options: EngineOptions,
        supervisor: SupervisorClient,
        logging: { level?: LogThreshold | undefined; logger?: LoggerFunction | undefined } = {},
        ensureR?: EnsureR
    ) {
        super();
        this.info = info;
        this.currentOptions = options;
        this.supervisor = supervisor;
        this.ensureR = ensureR;
        this.logger = new Logger(options.logger ?? logging.logger, logging.level);
        this.on('message', (message: JupyterMessage) => {
            if (OUTPUT_TYPES.has(message.msgType)) this.runs.get(message.parentMsgId)?.output.push(message);
            this.settleRequest(message);
            this.trackExecutionState(message);
            this.routeComm(message);
        });

        this.router = new MessageRouter(this);
        this.router.registerHandler('stream', new StreamHandler());
        this.router.registerHandler('execute_result', new ResultHandler());
        this.router.registerHandler('display_data', new DisplayHandler());
        this.router.registerHandler('error', new ErrorHandler());
        // a question of the R code to the host's UI (rstudioapi): 'ui', not 'input_request' (see UiRequest)
        this.router.registerHandler('input_request', {
            handle: async (message: JupyterMessage) => {
                const content = message.content as { prompt?: string; password?: boolean; jovian_ui?: { method?: string; params?: Record<string, unknown> } };
                if (!content?.jovian_ui) {
                    return false; // an ordinary prompt (readline()): the 'input_request' event
                }
                let answered = false;
                const reply = (answer: unknown) => {
                    if (answered) return;
                    answered = true;
                    this.sendInputReply(answer === undefined || answer === null ? '' : JSON.stringify(answer));
                };
                if (this.listenerCount('ui') === 0) {
                    reply(null);
                    return true;
                }
                const request: UiRequest = { method: content.jovian_ui.method ?? '', params: content.jovian_ui.params ?? {}, reply };
                this.emit('ui', request);
                return true;
            }
        });

        this.middleware = new MiddlewareChain();
        if (options.enableLogging) {
            this.middleware.use(new LoggingMiddleware());
        }
        if (options.enableMetrics) {
            this.middleware.use(new MetricsMiddleware());
        }

        this.readyPromise = this.connect();
    }

    /**
     * (Re)establishes the WebSocket to this.info's session and resolves
     * once it's ready. Used both by the constructor and by restart() --
     * info.sessionId/httpBase/wsBase don't change across a restart
     * (SessionRegistry::restartSession() replaces the kernel in place under
     * the same id), so reconnecting to the exact same URL is enough to pick
     * back up a session the supervisor just gave a fresh kernel.
     */
    private connect(): Promise<void> {
        // Defensive, not just for restart()'s benefit: closing an
        // already-closed/undefined socket is a no-op, so this is safe to
        // call unconditionally even from the constructor where this.ws is
        // still undefined.
        this.ws?.close();

        return new Promise((resolve, reject) => {
            this.logger.debug(`Connecting to session ${this.info.sessionId} at ${this.info.wsBase}`);
            const ws = new WebSocket(sessionSocketUrl(this.info));
            this.ws = ws;

            const onOpenError = () => reject(new Error(`WebSocket connection to session ${this.info.sessionId} failed`));
            const onCloseBeforeReady = () => reject(new Error(`Session ${this.info.sessionId} closed before it was ready`));
            const onReady = () => {
                cleanup();
                resolve();
            };
            const cleanup = () => {
                ws.removeEventListener('error', onOpenError);
                ws.removeEventListener('close', onCloseBeforeReady);
            };

            ws.addEventListener('error', onOpenError);
            ws.addEventListener('close', onCloseBeforeReady);
            ws.addEventListener('message', (event: MessageEvent) => {
                // The supervisor sends what it has queued as one WebSocket
                // frame, the JSON frames separated by '\n' (see
                // native/src/themisto/outbox.hpp); JSON text never contains
                // a raw newline.
                for (const text of String(event.data).split('\n')) {
                    if (text) void this.handleFrame(text, onReady);
                }
            });

            // Unlike the ready-phase handlers above (removed once ready
            // resolves), this listener stays for this socket's whole
            // lifetime. Without it, a kernel crash mid-execution left every
            // pending execute()/createShiny() call hanging forever --
            // nothing else ever settles those promises. Mirrors the old
            // child.on('exit') handler this replaces.
            //
            // `this.ws !== ws` guards against a stale event from a socket
            // restart() already superseded: closing the old one above is
            // async from the browser/runtime WebSocket's perspective, so
            // its 'close' can still fire after this.ws has moved on to a
            // newer connection.
            ws.addEventListener('close', () => {
                if (this.stopped || this.ws !== ws) {
                    return;
                }
                this.logger.error(`Session ${this.info.sessionId} connection closed unexpectedly`);
                this.dead = 'the connection to the supervisor was lost';
                this.emit('exit', { reason: 'WebSocket connection to the supervisor closed unexpectedly' });
                this.rejectWaiting();
                this.closeAllComms('connection lost');
                this.rejectPendingRequests(new Error('WebSocket connection to the supervisor closed unexpectedly'));
            });
        });
    }

    /**
     * Replaces this session's kernel process in place, keeping the same
     * session id -- recovers a crashed session (kernelExit/unexpected close
     * leaves the Session object itself alive but every execute() rejecting
     * forever otherwise), and doubles as Jupyter's "Restart Kernel" for a
     * still-healthy one. Not available after an explicit stop()/kill(): at
     * that point the caller's intent was to end the session, not reset it
     * -- create a new one instead via SessionManager.createSession().
     *
     * `options`, if given, switches this session's R installation on the
     * restart (rHome/rPath/etc) instead of reusing whatever it was created
     * with -- e.g. flip from R 4.4 to R 4.6 on the fly, without closing
     * this session and opening a new one (a different session id/WS URL)
     * just to pick a different R.
     */
    async restart(options?: Partial<EngineOptions>): Promise<void> {
        if (this.stopped) {
            throw new Error(`Cannot restart session ${this.info.sessionId}: it was already stopped`);
        }

        this.logger.info(`Restarting session ${this.info.sessionId}`);
        this.rejectWaiting();
        this.closeAllComms('kernel restarted');
        // The supervisor replaces a session's options wholesale, so send the
        // merge -- a restart that only switches rHome must keep the
        // workingDirectory, rLibs, ... the session was created with.
        const merged = options ? { ...this.currentOptions, ...withAbsolutePaths(options) } : undefined;

        // Reassigned synchronously, before awaiting anything below, so a
        // concurrent execute()/createShiny() call that reads this.readyPromise
        // while the restart is still in flight waits for the new connection
        // instead of racing the old (already-dead-or-dying) one.
        this.rejectPendingRequests(new Error('Session is restarting'));
        this.restarting = true;
        this.dead = undefined;
        const shutdownReply = this.watchFor('shutdown_reply');
        this.readyPromise = (async () => {
            try {
                const used = await this.supervisor.restartSession(this.info, merged);
                if (merged) {
                    this.currentOptions = withUsed(merged, used);
                }
            } finally {
                // The supervisor sent the old kernel a real shutdown_request
                // (restart: true); its shutdown_reply arrives on this (old)
                // socket as a normal 'shutdown_reply' event -- give it a
                // moment to land before that socket is replaced. (A kernel
                // that had already crashed never sends one, hence the short
                // cap.) In a finally so the watcher is always cleaned up.
                await shutdownReply(200);
            }
            await this.connect();
        })();

        try {
            await this.readyPromise;
        } finally {
            this.restarting = false;
        }
        this.logger.info(`Session ${this.info.sessionId} restarted`);
        this.emit('restarted');
    }

    private send(frame: Record<string, unknown>): void {
        this.ws?.send(JSON.stringify(frame));
    }

    private async handleMessage(text: string, history: HistoryCopy): Promise<void> {
        const record = (message: JupyterMessage) => history.add(message);
        try {
            const processed = await this.middleware.process(text);
            this.once('message', record);
            await this.router.route(processed); // (emits 'message' at once)
        } catch (error) {
            this.off('message', record);
            this.logger.error('Error handling message', error);
            this.emit('error', error);
        }
    }

    private async handleFrame(text: string, onReady: () => void): Promise<void> {
        let frame: WsFrame;
        try {
            frame = JSON.parse(text);
        } catch {
            return;
        }

        switch (frame.type) {
            case 'ready':
                onReady();
                break;

            case 'message': {
                // (as it is now: what came before an answer with the whole history is in that)
                const handled = this.handleMessage(text, this.history);
                // (one whose 'error' event nobody listens to rejects: an execution's end is told all the same)
                this.routed = Promise.allSettled([this.routed, handled]);
                await handled;
                break;
            }

            case 'executed':
                await this.routed; // its output, first
                this.settleRun(String(frame.id), frame as unknown as ExecutedFrame);
                break;

            case 'answer': {
                const ask = this.asks.get(String(frame.id));
                this.asks.delete(String(frame.id));
                if (typeof frame.error === 'string') ask?.reject(new Error(frame.error));
                else ask?.resolve(frame.result);
                break;
            }

            case 'log': {
                // A logger callback can't cross the process boundary to the
                // supervisor/kernel, so log output arrives as
                // {type:'log', level, message, data} frames instead and gets
                // replayed through this session's own Logger (built from the
                // original caller-supplied callback) here.
                const level: LogLevel = (frame.level as LogLevel) ?? 'info';
                this.logger[level](String(frame.message ?? ''), frame.data);
                break;
            }

            case 'kernelExit':
                if (!this.stopped) {
                    // with what the kernel printed as it went down (e.g. "[elara] FATAL: bad allocation"), not only its exit code
                    const reason = this.supervisor.describeKernelExit(typeof frame.reason === 'string' ? frame.reason : 'unknown reason');
                    this.logger.error(`R session process for ${this.info.sessionId} exited unexpectedly: ${reason}`);
                    this.dead = reason;
                    this.emit('exit', { reason });
                    this.rejectWaiting();
                    this.closeAllComms('kernel exited');
                    this.rejectPendingRequests(new Error(`Session process exited: ${reason}`));
                }
                break;

            case 'kernelRestarted':
                // Asked for by another client of this session (this one's own restart() is on its way to a new
                // connection by itself): what was running went with the old kernel.
                if (!this.stopped && !this.restarting) {
                    this.logger.info(`Session ${this.info.sessionId} was restarted by another client`);
                    const reason = 'The kernel was restarted by another client';
                    this.dead = undefined;
                    this.rejectWaiting(reason);
                    this.closeAllComms('kernel restarted');
                    this.rejectPendingRequests(new Error(reason));
                    this.emit('restarted');
                }
                break;

            case 'requestError': {
                // The supervisor refused a request or an execution outright
                // (unknown type for that channel, invalid option, session
                // gone) -- no reply will ever come.
                const id = typeof frame.id === 'string' ? frame.id : '';
                const error = new Error(typeof frame.error === 'string' ? frame.error : 'request rejected by the supervisor');
                const pending = this.pendingRequests.get(id);
                const run = this.runs.get(id);
                if (pending) {
                    clearTimeout(pending.timer);
                    this.pendingRequests.delete(id);
                    pending.reject(error);
                } else if (run) {
                    this.runs.delete(id);
                    run.reject(error);
                } else {
                    // Fire-and-forget (comm_*): nothing awaiting it.
                    this.emit('requestError', { id, error });
                }
                break;
            }

            default:
                break;
        }
    }

    /** Resolves once this session's R interpreter has started. */
    ready(): Promise<void> {
        return this.readyPromise;
    }

    /**
     * Runs code and resolves with what came of it. The supervisor runs a session's executions one at a time, in the
     * order they were sent, whichever client sent them; see ExecutionOptions for `timeout`, `stopOnError`, ...
     */
    async execute(code: string, options: ExecutionOptions = {}): Promise<ExecutionResult> {
        await this.whenAlive();
        const id = randomUUID();
        const done = this.expectRun(id);
        this.send({ type: 'execute', id, code, options: { ...options, timeout: options.timeout ?? DEFAULT_EXECUTION_TIMEOUT_MS } });
        return done;
    }

    /**
     * Has the supervisor run code with nobody waiting for it: in the same queue as execute(), without a timeout unless
     * given, and also when this process has ended. The job says how it is, waits for it and cancels it.
     */
    async submit(code: string, options: ExecutionOptions & { id?: string | undefined } = {}): Promise<Job> {
        await this.whenAlive();
        const { id } = await supervisorAnswer<JobInfo>(this.info, 'POST', `/sessions/${this.info.sessionId}/jobs`, { ...options, code });
        return this.job(id);
    }

    /** A job submitted before, by whichever client. */
    job(id: string): Job {
        return new Job(this.info, id);
    }

    /** The jobs of this session, of all its clients, the oldest first; those that ended a while ago are forgotten. */
    jobs(): Promise<JobInfo[]> {
        return listJobs(this.info);
    }

    // The end of the execution `id`, and its output from now on.
    /** @internal */
    expectRun(id: string): Promise<ExecutionResult> {
        return new Promise((resolve, reject) => this.runs.set(id, { output: [], resolve, reject }));
    }

    // It never came to be: nothing will be told of it.
    /** @internal */
    forgetRun(id: string): void {
        this.runs.delete(id);
    }

    private settleRun(id: string, { status, executionCount, userExpressions, error }: ExecutedFrame): void {
        const run = this.runs.get(id);
        if (!run) return; // another client's, or given up when the connection went
        this.runs.delete(id);
        if (status === 'timeout' || status === 'failed') {
            this.logger.error(`Execution ${id}: ${error}`);
            run.reject(new Error(error));
            return;
        }
        run.resolve({
            success: status === 'ok',
            status,
            output: run.output,
            ...(executionCount === undefined ? {} : { executionCount }),
            ...(status === 'aborted' ? { aborted: true } : {}),
            ...(error === undefined ? {} : { error: new Error(error) }),
            ...(userExpressions === undefined ? {} : { userExpressions })
        });
    }

    // Nothing will come any more of what the supervisor was asked for.
    private rejectWaiting(reason = 'Queue cleared'): void {
        const waiting = [...this.runs.values(), ...this.asks.values()];
        this.runs.clear();
        this.asks.clear();
        for (const one of waiting) one.reject(new Error(reason));
    }

    private refuseStopped(): void {
        if (this.stopped) throw new Error(`Session ${this.info.sessionId} was stopped; createSession() starts a new one`);
    }

    // Ready to be sent something. A kernel that has ended answers nothing: said at once, not after a timeout.
    private async whenAlive(): Promise<void> {
        this.refuseStopped();
        await this.readyPromise;
        this.refuseStopped(); // (in the meantime)
        if (this.dead !== undefined) {
            throw new Error(`The session's kernel has ended (${this.dead}); restart() starts a new one`);
        }
    }

    /**
     * The R packages this session has loaded (loadedNamespaces(): their DLLs are in use), asked of it now; undefined
     * when that can't be known -- code is running (it may load anything), or the kernel doesn't say (not Elara).
     * Asking never interrupts: the kernel may be running a cell this client did not send (one left running after its
     * timeout, or started before this client attached), and a question that waits behind it only gives up.
     */
    async loadedRPackages(): Promise<string[] | undefined> {
        if ((this.currentOptions.kernelType ?? 'r') !== 'r' || this.isStopped) return undefined;
        try {
            return (await this.ask<{ packages: string[] | null }>('loaded-packages')).packages ?? undefined;
        } catch {
            return undefined;
        }
    }

    /**
     * Answers a pending input_request -- this session emits one (see the
     * 'input_request' event, content: {prompt, password}) whenever the
     * kernel calls input()/readline()/scan() during an execute() that was
     * given { allowStdin: true }, and genuinely blocks its single execution
     * thread until this arrives (ServerZmqImpl::sendStdin() in
     * native/src/adrastea/transport/server/server_zmq_impl.cpp does a real,
     * untimed ZMQ recv underneath). Fire-and-forget like interrupt(): the
     * reply that eventually unblocks the kernel surfaces through the
     * *execute_request's own* execute_reply/stream messages, not through a
     * reply to this call.
     */
    sendInputReply(value: string): void {
        this.send({ type: 'inputReply', value });
    }

    /**
     * What the session ran and what each execution produced (code + every
     * iopub message): the last 200, whichever client ran them. The
     * supervisor keeps it for as long as the session lives, restarts of the
     * kernel included, so a session attached to with attachSession() has
     * what ran before. For e.g. rebuilding a UI's transcript.
     *
     * Not the same thing as queryKernelHistory(): that one asks the *kernel
     * itself* what it remembers running (input code only, lost when the
     * kernel is restarted).
     */
    getHistory(): ExecutionHistoryEntry[] {
        return this.history.entries;
    }

    // Starts from the history the supervisor has, for a session that was there before this client.
    /** @internal */
    async loadHistory(): Promise<void> {
        await this.readyPromise;
        const id = randomUUID();
        const loaded = new Promise<void>((resolve, reject) => {
            this.asks.set(id, {
                // (replaced as the answer arrives: any message after it is not in it)
                resolve: (recorded: RecordedExecution[]) => { this.history = new HistoryCopy(recorded); resolve(); },
                reject
            });
        });
        this.send({ type: 'ask', id, what: 'history' });
        await loaded;
    }

    /**
     * Sends a real Jupyter history_request and resolves with the kernel's
     * own history_reply (KernelCore::historyRequest() ->
     * HistoryManager::processRequest(), native/src/adrastea/core/history/)
     * -- the kernel's own authoritative record of what it has executed,
     * independent of which client (or how many, over how many reconnects)
     * actually ran it. Defaults to the 100 most recent executions ('tail').
     * See KernelHistoryOptions' own doc comment for the other access modes,
     * and getHistory()'s doc comment for how this differs from that.
     */
    async queryKernelHistory(options: KernelHistoryOptions = {}): Promise<KernelHistoryEntry[]> {
        // Wire field names are snake_case (Jupyter's history_request).
        const content: Record<string, unknown> = {
            hist_access_type: options.histAccessType ?? 'tail',
            output: options.output ?? false,
            raw: options.raw ?? true,
            n: options.n ?? 100
        };
        for (const key of ['session', 'start', 'stop', 'pattern', 'unique'] as const) {
            if (options[key] !== undefined) content[key] = options[key];
        }
        const reply = await this.request<{ history?: KernelHistoryEntry[] }>('history_request', content);
        return reply.history ?? [];
    }

    /**
     * Sends interrupt_request over the control channel and resolves true if
     * the kernel acknowledged it (interrupt_reply, status ok), false if it
     * didn't within `options.timeout` (default 5s) or the session is gone --
     * never rejects, since a caller typically fires this from a "stop"
     * button and has nothing useful to do with an error.
     *
     * A real interrupt: the kernel services its control channel on a
     * separate thread while code runs, so this is answered immediately even
     * mid-execution, and the running code is broken out of exactly as Ctrl-C
     * would (R: an interrupt condition; Python: KeyboardInterrupt). The
     * interrupted execute() resolves with success: false. Interrupting an
     * idle kernel does nothing. Limits: code blocked inside a native call
     * that never returns to the interpreter (a long C extension call, a
     * blocking socket read) is only interrupted once it does, and a kernel
     * waiting on an input() / readline() reply must be answered (or its
     * execute() timed out) first.
     */
    async interrupt(options: { timeout?: number | undefined } = {}): Promise<boolean> {
        try {
            const reply = await this.request<InterruptReplyContent>('interrupt_request', {}, { timeout: options.timeout ?? 5000 });
            return reply.status === 'ok';
        } catch {
            return false;
        }
    }

    /**
     * The latest iopub `status` the kernel reported ('busy' while it is
     * handling a request, 'idle' between them) -- undefined until the first
     * one arrives. Also available as the 'status' event.
     */
    get executionState(): ExecutionState | undefined {
        return this.kernelExecutionState;
    }

    /**
     * Sends any of the Jupyter requests that have a plain request/reply
     * shape and resolves with the kernel's reply content: complete_request,
     * inspect_request, is_complete_request, kernel_info_request,
     * history_request, comm_info_request (shell) and interrupt_request
     * (control) -- the typed methods below (complete(), inspect(), ...) are
     * this with the right message type and content filled in. Rejects on a
     * reply whose status is 'error'/'aborted', when the supervisor refuses
     * the request, on timeout, or if the session goes away first.
     *
     * Deliberately not for execute_request (use execute(): it owns the
     * queue/timeout/stdin semantics), input_reply (sendInputReply()) or
     * shutdown_request (stop()/restart()) -- the supervisor rejects those.
     */
    async request<T = any>(msgType: string, content: Record<string, unknown> = {}, options: { timeout?: number | undefined } = {}): Promise<T> {
        return this.sendRequest<T>(msgType, content, options);
    }

    // `waitForCell`: false has the supervisor say so, rather than wait, when a complete/inspect can't be answered now.
    private async sendRequest<T>(msgType: string, content: Record<string, unknown>, options: BusyRequestOptions): Promise<T> {
        await this.whenAlive();

        const id = randomUUID();
        const timeoutMs = options.timeout ?? DEFAULT_REQUEST_TIMEOUT_MS;
        const channel = msgType === 'interrupt_request' || msgType === 'debug_request' ? 'control' : 'shell';
        const replyType = replyTypeOf(msgType);

        return new Promise<T>((resolve, reject) => {
            const timer = setTimeout(() => {
                this.pendingRequests.delete(id);
                reject(new Error(`Timed out waiting for a ${replyType} after ${timeoutMs}ms`));
            }, timeoutMs);

            this.pendingRequests.set(id, {
                replyType,
                resolve: resolve as (content: unknown) => void,
                reject,
                timer
            });

            this.send({ type: 'request', id, channel, msgType, content, ...(options.waitForCell === false ? { waitForCell: false } : {}) });
        });
    }

    // busy/idle come in pairs per request the kernel handles -- and an
    // interrupt is handled WHILE an execution is running, so its idle must
    // not flip the state to idle under a still-running execution. Busy while
    // any request is outstanding.
    private trackExecutionState(message: JupyterMessage): void {
        if (message.msgType !== 'status') {
            return;
        }
        const state = (message.content as { execution_state?: ExecutionState })?.execution_state;
        if (state === 'busy') {
            this.busyRequests.add(message.parentMsgId);
            this.kernelExecutionState = 'busy';
        } else if (state === 'idle') {
            this.busyRequests.delete(message.parentMsgId);
            this.kernelExecutionState = this.busyRequests.size > 0 ? 'busy' : 'idle';
        } else {
            this.kernelExecutionState = state;
        }
    }

    // Routes the kernel's comm traffic to the Comm objects.
    private routeComm(message: JupyterMessage): void {
        const content = message.content as { comm_id?: string; target_name?: string; data?: Record<string, unknown> } | undefined;
        const commId = content?.comm_id;
        if (!commId) {
            return;
        }
        switch (message.msgType) {
            case 'comm_open': {
                if (this.comms.has(commId)) {
                    return;
                }
                const comm = new Comm(commId, content?.target_name ?? '', this);
                this.comms.set(commId, comm);
                if (content?.target_name === 'jovian.ui') {
                    // the R kernel's notifications to the host's UI (rstudioapi): 'ui' events (see UiRequest)
                    comm.on('message', (data: { method?: string; params?: Record<string, unknown> }) => {
                        const request: UiRequest = { method: data?.method ?? '', params: data?.params ?? {} };
                        this.emit('ui', request);
                    });
                    break;
                }
                this.emit('comm', comm, content?.data ?? {});
                break;
            }
            case 'comm_msg':
                this.comms.get(commId)?.receiveMessage(content?.data ?? {});
                break;
            case 'comm_close': {
                const comm = this.comms.get(commId);
                this.comms.delete(commId);
                comm?.receiveClose(content?.data ?? {});
                break;
            }
            default:
                break;
        }
    }

    private closeAllComms(reason: string): void {
        for (const comm of this.comms.values()) {
            comm.receiveClose({ reason });
        }
        this.comms.clear();
        this.busyRequests.clear();
    }

    private settleRequest(message: JupyterMessage): void {
        const pending = this.pendingRequests.get(message.parentMsgId);
        if (!pending || message.msgType !== pending.replyType) {
            return;
        }
        clearTimeout(pending.timer);
        this.pendingRequests.delete(message.parentMsgId);

        const content = message.content as { status?: string; ename?: string; evalue?: string } | undefined;
        if (content?.status === 'error') {
            pending.reject(new Error(content.evalue ?? content.ename ?? `${pending.replyType} reported an error`));
        } else if (content?.status === 'aborted') {
            pending.reject(new Error(`${pending.replyType} was aborted: an earlier request failed with stopOnError`));
        } else {
            pending.resolve(message.content);
        }
    }

    private rejectPendingRequests(error: Error): void {
        for (const [id, pending] of this.pendingRequests) {
            clearTimeout(pending.timer);
            pending.reject(error);
            this.pendingRequests.delete(id);
        }
    }

    // Starts listening for `msgType` NOW and returns a function that waits
    // (up to its timeout) for it -- so a message that arrives before the
    // caller gets around to waiting (e.g. a shutdown_reply that lands while
    // the HTTP stop call is still in flight) is not missed. Never rejects:
    // resolves undefined on timeout.
    private watchFor(msgType: string): (timeoutMs: number) => Promise<JupyterMessage | undefined> {
        let received: JupyterMessage | undefined;
        let notify: (() => void) | undefined;
        const listener = (message: JupyterMessage) => {
            if (message.msgType !== msgType) return;
            received = message;
            this.off('message', listener);
            notify?.();
        };
        this.on('message', listener);

        return (timeoutMs: number) => new Promise((resolve) => {
            if (received) {
                resolve(received);
                return;
            }
            const timer = setTimeout(() => {
                this.off('message', listener);
                resolve(undefined);
            }, timeoutMs);
            notify = () => {
                clearTimeout(timer);
                resolve(received);
            };
        });
    }

    /**
     * What the supervisor knows about this session's kernel process right
     * now: lifecycle status, pid, memory, working directory and the
     * heartbeat (round-trip time of the last ping, missed pings). The
     * heartbeat is answered by a kernel thread separate from the one that
     * runs code, so it stays live while the kernel is busy -- unlike
     * kernelInfo(), which would wait for the running code to finish.
     */
    async status(): Promise<SessionStatusInfo> {
        const { status, body } = await supervisorRequest(this.info, 'GET', `/sessions/${this.info.sessionId}`);
        if (status !== 200) throw new Error(`Could not read the status of session ${this.info.sessionId} (HTTP ${status})`);
        return body as SessionStatusInfo;
    }

    /**
     * complete_request: completions for the code at `cursorPos` (default: the
     * end of `code`, in code points). While an R session runs a cell, a helper
     * R process with the same packages attached answers instead (its matches
     * plus the session's own names from its last finished cell; `metadata`
     * [ANSWERED_BY] is 'helper'). See BusyRequestOptions for `waitForCell`.
     */
    async complete(code: string, cursorPos: number = code.length, options: BusyRequestOptions = {}): Promise<CompleteReplyContent> {
        return this.sendRequest<CompleteReplyContent>('complete_request', { code, cursor_pos: cursorPos }, this.busyRequest(options));
    }

    // A complete/inspect: while an R session is busy, its helper may take longer than a kernel would.
    private busyRequest(options: BusyRequestOptions): BusyRequestOptions {
        const helped = (this.currentOptions.kernelType ?? 'r') === 'r' && (this.runs.size > 0 || this.asks.size > 0 || this.executionState === 'busy');
        return { ...options, timeout: options.timeout ?? (helped ? BUSY_R_REQUEST_TIMEOUT_MS : undefined) };
    }

    /**
     * inspect_request: documentation/details for the symbol at `cursorPos`
     * (default: the end of `code`). While an R session runs a cell, a helper
     * R process with the same packages attached answers for anything it can
     * find -- a package's function, its help page -- (`metadata`
     * [ANSWERED_BY] is 'helper'); something only the busy session has (an
     * object it created) still waits for the cell. See BusyRequestOptions for
     * `waitForCell`.
     */
    async inspect(code: string, cursorPos: number = code.length, detailLevel: 0 | 1 = 0, options: BusyRequestOptions = {}): Promise<InspectReplyContent> {
        return this.sendRequest<InspectReplyContent>('inspect_request', { code, cursor_pos: cursorPos, detail_level: detailLevel }, this.busyRequest(options));
    }

    /**
     * is_complete_request: whether `code` is a complete statement, needs more
     * lines ('incomplete', with an `indent` hint when the kernel has one),
     * or can never parse ('invalid') -- what a console needs to decide
     * between "run it" and "keep prompting".
     */
    isComplete(code: string): Promise<IsCompleteReplyContent> {
        return this.request<IsCompleteReplyContent>('is_complete_request', { code });
    }

    /** kernel_info_request: what the kernel is -- implementation, language and its version, protocol version, banner. */
    kernelInfo(): Promise<KernelInfoReplyContent> {
        return this.request<KernelInfoReplyContent>('kernel_info_request');
    }

    /** comm_info_request: the comms currently open in the kernel, optionally only those for one target. */
    // ---- what only one kernel can do: session.r (Elara), session.stata (Callisto) ------------------------------

    private rFeatures: RSession | undefined;
    private stataFeatures: StataSession | undefined;

    /** What only an R session can do -- its packages, R's help, a Shiny app -- or undefined for another kernel. */
    get r(): RSession | undefined {
        if ((this.currentOptions.kernelType ?? 'r') !== 'r') return undefined;
        return (this.rFeatures ??= new RSession(this));
    }

    /** What only a Stata session can do -- the dataset in its memory -- or undefined for another kernel. */
    get stata(): StataSession | undefined {
        if (this.currentOptions.kernelType !== 'stata') return undefined;
        return (this.stataFeatures ??= new StataSession(this));
    }

    // The installer and the log, for session.r (SessionManager gives the installer; attachSession()'s have it too)
    /** @internal */
    get installer(): EnsureR | undefined { return this.ensureR; }
    /** @internal */
    get log(): Logger { return this.logger; }

    /**
     * The Jupyter debug protocol (JEP 47): a Debug Adapter Protocol request (`command`, `args`), sent as a
     * debug_request on the control channel -- so also while a cell runs or is stopped at a breakpoint -- and its DAP
     * response. The kernel's DAP events ("stopped", "continued", ...) arrive as 'debug_event' events. R sessions
     * (Elara) have a debugger: see site/pages/guides/debugging.md.
     */
    async debugRequest<T = any>(command: string, args: Record<string, unknown> = {}, options: { timeout?: number | undefined } = {}): Promise<DapResponse<T>> {
        this.debugSeq += 1;
        return this.request<DapResponse<T>>('debug_request', { seq: this.debugSeq, type: 'request', command, arguments: args }, options);
    }

    // ---- the session's variables, for a variables pane and a data viewer (R: hera's variables.R; Python: Carpo) ----

    /**
     * The objects of an R session's global environment, or a Python session's `__main__` (not modules, not names
     * starting with `_`): name, type, size, a one-line preview, and whether it is a table readTable() reads. Stata
     * sessions have a dataset instead: stataDataset().
     */
    async listVariables(options: { timeout?: number | undefined } = {}): Promise<SessionVariable[]> {
        return this.ask<SessionVariable[]>('variables', {}, options.timeout);
    }

    /**
     * Rows of a table in the session -- an R data frame or matrix, a pandas DataFrame or Series, a numpy array, a
     * polars DataFrame -- as text, as the language prints them: `count` rows (default 100, at most 100 000) from
     * `start` (1, the first), with its columns and number of rows.
     */
    async readTable(name: string, options: { start?: number | undefined; count?: number | undefined; timeout?: number | undefined } = {}): Promise<TablePage> {
        return this.ask<TablePage>('table', { name, start: options.start, count: options.count }, options.timeout);
    }

    // Something the supervisor asks the kernel and answers itself, in its turn among the session's executions.
    // `timeout`: the supervisor's own when not given.
    /** @internal */
    async ask<T>(what: string, args: Record<string, unknown> = {}, timeout?: number, id: string = randomUUID()): Promise<T> {
        await this.whenAlive();
        const answer = new Promise<T>((resolve, reject) => this.asks.set(id, { resolve, reject }));
        this.send({ type: 'ask', id, what, args, timeout });
        return answer;
    }

    // A function of hera's in an R session (.jv.rpc.*).
    /** @internal */
    async rpc<T>(method: string, args: Record<string, unknown>, timeout: number): Promise<T> {
        return this.ask<T>('r', { method, args }, timeout);
    }

    commInfo(targetName?: string): Promise<CommInfoReplyContent> {
        return this.request<CommInfoReplyContent>('comm_info_request', targetName === undefined ? {} : { target_name: targetName });
    }

    // comm_open/comm_msg/comm_close have no reply -- the kernel's side of a
    // comm arrives as 'comm_open'/'comm_msg'/'comm_close' events (and a
    // comm_open for a target the kernel doesn't know is answered with a
    // comm_close whose parentMsgId is the msgId returned here). Each returns
    // the msg id it was sent under for that correlation.
    private async sendComm(msgType: string, content: Record<string, unknown>): Promise<string> {
        await this.whenAlive();
        const id = randomUUID();
        this.send({ type: 'request', id, channel: 'shell', msgType, content });
        return id;
    }

    /** Opens a comm to a kernel-side `targetName`; resolves with its comm id and the msg id it was sent under. */
    async commOpen(targetName: string, data: Record<string, unknown> = {}, commId: string = randomUUID()): Promise<{ commId: string; msgId: string }> {
        const msgId = await this.sendComm('comm_open', { comm_id: commId, target_name: targetName, data });
        return { commId, msgId };
    }

    /**
     * Opens a comm to a kernel-side `targetName` and returns it as a Comm
     * object (send()/close(), 'message'/'close' events). If the kernel has
     * no such target it answers with a comm_close, so the returned comm
     * emits 'close' shortly after. Kernel-initiated comms arrive as this
     * session's 'comm' event instead: `session.on('comm', (comm, data) => ...)`.
     */
    async openComm(targetName: string, data: Record<string, unknown> = {}): Promise<Comm> {
        const commId = randomUUID();
        const comm = new Comm(commId, targetName, this);
        // Registered before the request goes out so nothing the kernel
        // sends in reply can arrive for a comm we haven't heard of yet.
        this.comms.set(commId, comm);
        try {
            await this.commOpen(targetName, data, commId);
        } catch (error) {
            this.comms.delete(commId);
            throw error;
        }
        return comm;
    }

    /** Sends `data` over an open comm. */
    commMsg(commId: string, data: Record<string, unknown> = {}): Promise<string> {
        return this.sendComm('comm_msg', { comm_id: commId, data });
    }

    /** Closes a comm. */
    commClose(commId: string, data: Record<string, unknown> = {}): Promise<string> {
        return this.sendComm('comm_close', { comm_id: commId, data });
    }

    /** Stops the R session and waits for its process to exit. */
    async stop(): Promise<void> {
        if (this.stopped) {
            return;
        }
        this.stopped = true;
        this.logger.info(`Stopping session ${this.info.sessionId}`);
        this.rejectWaiting();
        this.closeAllComms('session stopped');
        this.rejectPendingRequests(new Error('Session stopped'));
        const shutdownReply = this.watchFor('shutdown_reply');
        try {
            await this.supervisor.stopSession(this.info);
        } finally {
            await shutdownReply(SHUTDOWN_REPLY_WAIT_MS);
        }
        await this.closeSocket();
        this.emit('stopped');
    }

    /**
     * Closes this client's connection without stopping the kernel (used by
     * SessionManager.detach() in persistent mode). The Session is unusable
     * afterwards; SessionManager.attachSession() makes a new one.
     */
    disconnect(): Promise<void> {
        if (this.stopped) return Promise.resolve();
        this.stopped = true;
        this.rejectWaiting();
        this.rejectPendingRequests(new Error('Session was disconnected'));
        return this.closeSocket();
    }

    // Resolves once the socket has really closed: a process that exits
    // with it still closing trips an assertion in Node on Windows.
    private closeSocket(): Promise<void> {
        const ws = this.ws;
        if (!ws || ws.readyState === WebSocket.CLOSED) return Promise.resolve();
        return new Promise((resolve) => {
            const done = () => { clearTimeout(timer); resolve(); };
            const timer = setTimeout(done, 2000);
            ws.addEventListener('close', done, { once: true });
            ws.close();
        });
    }

    /** Skips the graceful shutdown protocol -- only for cleanup on the way out. */
    kill(): void {
        if (!this.stopped) {
            this.stopped = true;
            this.logger.warn(`Force-closing session ${this.info.sessionId}`);
            // Without this, an execute() call still in flight when kill()
            // runs (e.g. one blocked waiting on a crashed kernel) never
            // settles -- closing the socket alone doesn't reject it.
            this.rejectWaiting();
            this.rejectPendingRequests(new Error('Session was killed'));
            this.ws?.close();
        }
    }
}

export class SessionManager {
    private readonly logLevel: LogThreshold;
    private readonly customLogger: LoggerFunction | undefined;
    private readonly logger: Logger;
    private readonly supervisor: SupervisorClient;
    private readonly sessions = new Set<Session>();
    private exitHandlerRegistered = false;

    /**
     * Quiet by default: only one-time setup notices, warnings and errors are
     * printed. See SessionManagerOptions for `logLevel`, `logger` and
     * `kernelOutput` (and the JOVIAN_LOG_LEVEL / JOVIAN_KERNEL_OUTPUT variables).
     */
    constructor(options: SessionManagerOptions = {}) {
        this.logLevel = options.logLevel ?? defaultLogLevel();
        this.customLogger = options.logger;
        this.logger = new Logger(this.customLogger, this.logLevel);
        const verbose = this.logLevel === 'trace' || this.logLevel === 'debug';
        const forwardKernelOutput = options.kernelOutput ?? (Boolean(process.env.JOVIAN_KERNEL_OUTPUT) || verbose);
        const persistent = options.persistent === true ? {} : options.persistent || undefined;
        this.supervisor = new SupervisorClient(this.logger, {
            forwardKernelOutput,
            busyHelper: options.busyHelper ?? true,
            args: supervisorArgs(options),
            persistent: persistent && {
                stateFile: persistent.stateFile ?? joinPath(homedir(), '.jovian', 'supervisor.json'),
                idleShutdownMinutes: persistent.idleShutdownMinutes ?? 60
            }
        });
    }

    /**
     * Anything else of the supervisor's HTTP API (site/pages/protocol.md), which starts if it isn't running:
     * `request('GET', '/hosting/apps')`. Resolves with the JSON answer; rejects with the supervisor's reason.
     */
    async request<T = any>(method: 'GET' | 'POST' | 'PUT' | 'DELETE', path: string, body?: unknown): Promise<T> {
        return supervisorAnswer<T>(await this.supervisor.endpoint(), method, path, body);
    }

    /** The sessions whose history is on disk (SessionManagerOptions.history), the last used first. */
    async savedHistories(): Promise<SavedHistory[]> {
        return (await this.request<{ sessions: SavedHistory[] }>('GET', '/history')).sessions;
    }

    /** What a session of savedHistories() ran, as Session.getHistory() has it. */
    async savedHistory(sessionId: string): Promise<ExecutionHistoryEntry[]> {
        return new HistoryCopy(await this.request<RecordedExecution[]>('GET', `/history/${encodeURIComponent(sessionId)}`)).entries;
    }

    /**
     * Every session in the supervisor -- with `persistent`, including those a
     * previous process created (a window reload, a restart of the host app).
     * Starts the supervisor if none is running.
     */
    async listSessions(): Promise<SupervisorSessionInfo[]> {
        return this.supervisor.listSessions();
    }

    /**
     * A Session for one that already exists in the supervisor (from
     * listSessions()): reconnects to its kernel, which kept running. Its
     * options are the ones it was created with, and getHistory() has what it
     * ran before, with its output.
     */
    async attachSession(sessionId: string): Promise<Session> {
        const existing = [...this.sessions].find((s) => s.info.sessionId === sessionId);
        if (existing) return existing;

        const listed = (await this.supervisor.listSessions()).find((s) => s.sessionId === sessionId);
        if (!listed) {
            throw new Error(`The supervisor has no session ${sessionId}`);
        }
        const options: EngineOptions = listed.options ? givenOptions(listed.options) : { kernelType: listed.kernelType as EngineOptions['kernelType'] };
        const info = await this.supervisor.connectionFor(sessionId);
        const session = new Session(info, options, this.supervisor, { level: this.logLevel, logger: this.customLogger },
            (request, options) => this.ensureRPackage(request, options));
        this.sessions.add(session);
        this.registerExitHandler();
        try {
            await session.ready();
            await session.loadHistory();
        } catch (error) {
            this.sessions.delete(session);
            throw error;
        }
        return session;
    }

    /**
     * Lets go of every session without stopping them (persistent mode): the
     * connections close, the kernels keep running, and a later
     * SessionManager can attachSession() to them. Without `persistent` the
     * supervisor ends with this process anyway, so this is stopAll().
     */
    async detach(): Promise<void> {
        if (!this.supervisor.isPersistent) {
            await this.stopAll();
            return;
        }
        await Promise.all([...this.sessions].filter((session) => !session.isStopped).map((session) => session.disconnect()));
        this.sessions.clear();
    }

    /** Creates a new R session in its own OS process and waits for it to be ready. */
    async createSession(requested: EngineOptions = {}): Promise<Session> {
        // Paths made absolute against this process's working directory. The supervisor finds R / Python / Stata when
        // rHome / pythonHome / stataHome were not given, and says which. Nothing is installed first: the R kernel
        // carries its own R code (hera) and needs no R package.
        const given = withAbsolutePaths(requested);
        // (waits there while an install replaces packages in its library or environment)
        const { info, used } = await this.supervisor.createSession(given);
        const options = withUsed(given, used);
        const session = new Session(info, options, this.supervisor, { level: this.logLevel, logger: this.customLogger },
            (request, options) => this.ensureRPackage(request, options));
        this.sessions.add(session);
        this.registerExitHandler();

        try {
            await session.ready();
        } catch (error) {
            this.sessions.delete(session);
            throw error;
        }

        return session;
    }

    /**
     * Installs or updates an R package, and what its dependency tree needs, into the first of `options.libraries`.
     * The work runs in a packages session of the supervisor's -- an R session of its own, kept warm between installs and
     * stopped after a few idle minutes -- never in a caller's session. An update that would replace packages waits
     * while the supervisor's other sessions on the library have them loaded, and new ones start only once it is done.
     */
    ensureRPackage(request: EnsureRPackageRequest, options: EnsureRPackageOptions): Promise<RPackageResult> {
        this.registerExitHandler();
        return this.supervisor.install<RPackageResult, RPackageProgress>('r', {
            ...request,
            rHome: resolvePath(options.rHome),
            libraries: (options.libraries ?? []).filter((library) => library.length > 0).map((library) => resolvePath(library)),
            minRVersion: options.minRVersion,
            onDemandField: options.onDemandField,
            timeoutMs: options.timeoutMs,
            whenInUse: options.whenInUse
        }, options);
    }

    /**
     * Installs what a Python app needs into the virtual environment `venvDir` (made by ensurePythonEnvironment()), with
     * pip in a process of its own. An install that would replace packages already installed waits while the supervisor's
     * Python sessions use the environment (their `venvPath`), and new ones on it start only once it is done. With no
     * session on it, pip isn't asked first what it would replace: new sessions wait for the whole install.
     */
    ensurePythonPackages(venvDir: string, request: PythonPackageRequest, options: PythonPackageOptions = {}): Promise<PythonPackageResult> {
        this.registerExitHandler();
        return this.supervisor.install<PythonPackageResult>('python', { ...pythonInstallRequest(request, options), venv: resolvePath(venvDir) }, { onOutput: options.onOutput });
    }

    /**
     * Makes the virtual environment `venvDir` with this Python when it is missing, or re-makes it when it was made from
     * another (see ensurePythonEnvironment()). Re-making empties it: it first waits while the supervisor's Python
     * sessions use it, and new ones on it start only once it is made.
     */
    async ensurePythonEnvironment(pythonExecutable: string, venvDir: string, onOutput?: (line: string) => void): Promise<void> {
        this.registerExitHandler();
        await this.supervisor.install('python-environment', { python: resolvePath(pythonExecutable), venv: resolvePath(venvDir) }, { onOutput });
    }

    /** Gracefully stops every session managed by this instance. */
    async stopAll(): Promise<void> {
        await Promise.all([...this.sessions].map((session) => session.stop()));
        this.sessions.clear();
        // Persistent: the supervisor is asked to stop (with any session another
        // process left in it) and forgotten.
        await this.supervisor.shutdown();
    }

    /**
     * Forcibly terminates every session. Prefer stopAll(), but a session
     * whose R interpreter is blocked in a long-running call (e.g.
     * shiny::runApp()) can't process a graceful shutdown until that call
     * returns -- callers wanting a bounded-time exit (e.g. a Ctrl+C
     * handler) should race stopAll() against a timeout and fall back to this.
     */
    killAll(): void {
        for (const session of this.sessions) session.kill();
        this.sessions.clear();
        this.supervisor.kill();
    }

    // Safety net: if the parent process exits (including via Ctrl+C) without
    // an explicit stopAll(), don't leave the supervisor and its spawned
    // kernel processes orphaned in the background.
    private registerExitHandler(): void {
        if (this.exitHandlerRegistered) return;
        this.exitHandlerRegistered = true;
        process.once('exit', () => {
            // Persistent: the sessions are meant to outlive this process --
            // only this process's connections to them close.
            if (this.supervisor.isPersistent) {
                for (const session of this.sessions) void session.disconnect();
                return;
            }
            for (const session of this.sessions) session.kill();
            this.supervisor.kill();
        });
    }
}

