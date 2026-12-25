import { spawn, type ChildProcess } from 'child_process';
import { closeSync, mkdirSync, openSync, readFileSync, rmSync, statSync, unlinkSync, writeFileSync } from 'fs';
import { createInterface } from 'readline';
import { dirname, resolve as resolvePath } from 'path';
import type { EngineOptions, SessionManagerOptions, SessionStatusInfo } from '../types/index.js';
import { Logger } from '../utils/logger.js';
import { supervisorExecutable } from './native-paths.js';
import { install, supervisorRequest, type InstallListener } from './supervisor-http.js';

/** Kernel output lines worth attaching to an error. */
const NOTABLE_OUTPUT = /error|fatal|warning|failed|cannot|not found|no such/i;
/** The version of the supervisor's API this library uses (kApiVersion in native/src/themisto/http_api.hpp). */
const API_VERSION = 2;
/** How far back describeKernelExit() looks for what a crashed kernel printed. */
const KERNEL_EXIT_OUTPUT_WINDOW_MS = 15_000;

export interface SessionConnectionInfo {
    sessionId: string;
    httpBase: string;
    wsBase: string;
    /** The supervisor's access token -- sent with every request. */
    token: string;
}

/** A session as the supervisor lists it: its status plus the options it was started with. */
export type SupervisorSessionInfo = SessionStatusInfo & { options?: Partial<EngineOptions> };

interface CreateSessionResponse {
    sessionId?: string;
    status?: string;
    error?: string;
    options?: Partial<EngineOptions>;
}

// Pulled out as its own pure function (rather than inlined in createSession/
// restartSession) so the exact shape sent to the supervisor's POST /sessions
// and .../restart bodies is unit-testable without a supervisor or
// spawning a real supervisor process. Undefined fields are dropped by
// JSON.stringify() (e.g. rHome for a 'python' session), so passing every
// field unconditionally is harmless -- session_registry.cpp's
// parseSessionOptions() only reads the ones matching kernelType anyway.
export function buildSessionOptionsBody(options: Partial<EngineOptions>): Record<string, unknown> {
    return {
        kernelType: options.kernelType,
        rHome: options.rHome,
        rPath: options.rPath,
        rLibs: options.rLibs,
        pandocPath: options.pandocPath,
        pythonHome: options.pythonHome,
        pythonPath: options.pythonPath,
        venvPath: options.venvPath,
        stataHome: options.stataHome,
        stataEdition: options.stataEdition,
        arkPath: options.arkPath,
        kernelName: options.kernelName,
        kernelArgv: options.kernelArgv,
        kernelEnv: options.kernelEnv,
        kernelInterruptMode: options.kernelInterruptMode,
        workingDirectory: options.workingDirectory,
        queueSize: options.queueSize,
        limits: options.limits
    };
}

/** What a session was given, of the options the supervisor lists: it names them all, those not given as empty. */
export function givenOptions(listed: Partial<EngineOptions> | undefined): Partial<EngineOptions> {
    return Object.fromEntries(Object.entries(listed ?? {}).filter(([, value]) =>
        value !== undefined && value !== null && value !== '' && !(typeof value === 'object' && Object.keys(value).length === 0)));
}

/** `given`, with what the supervisor used (the runtime it found) where it says nothing, and the limits that hold. */
export function withUsed(given: EngineOptions, used: Partial<EngineOptions> | undefined): EngineOptions {
    const added = Object.entries(used ?? {}).filter(([name]) => name === 'limits' || !given[name as keyof EngineOptions]);
    return { ...given, ...Object.fromEntries(added) };
}

/** The supervisor's command line for what a SessionManager is asked for. */
export function supervisorArgs({ limits, warmKernels, history, apps }: SessionManagerOptions): string[] {
    const args: [string, string | number | undefined][] = [
        ['--max-memory-mb', limits?.memoryMb],
        ['--max-running-seconds', limits?.runningSeconds],
        ['--warm-kernels', warmKernels],
        ['--history-dir', history && resolvePath(history.folder)],
        ['--history-days', history?.days],
        ['--apps', apps && resolvePath(apps)]
    ];
    return args.flatMap(([name, value]) => value === undefined ? [] : [name, String(value)]);
}

/** Where a running supervisor listens, and the token its API requires. */
export interface SupervisorEndpoint {
    httpBase: string;
    wsBase: string;
    token: string;
    /** The supervisor's process id. */
    pid: number;
}

/** A session's WebSocket URL, with the token (Node's WebSocket cannot send headers). */
export function sessionSocketUrl(info: SessionConnectionInfo): string {
    const base = `${info.wsBase}/sessions/${info.sessionId}/messages`;
    return info.token ? `${base}?token=${encodeURIComponent(info.token)}` : base;
}

/** See SessionManagerOptions.persistent. */
export interface PersistentSupervisorOptions {
    stateFile: string;
    idleShutdownMinutes: number;
}

/** Reads a state file written by a persistent SupervisorClient (undefined if there is none, or it is unreadable). */
export function readSupervisorState(stateFile: string): SupervisorEndpoint | undefined {
    try {
        const state = JSON.parse(readFileSync(stateFile, 'utf8')) as Partial<SupervisorEndpoint>;
        if (typeof state.httpBase === 'string' && typeof state.wsBase === 'string' && typeof state.token === 'string') {
            return { httpBase: state.httpBase, wsBase: state.wsBase, token: state.token, pid: Number(state.pid) || 0 };
        }
    } catch {
        // No supervisor recorded, or the file is damaged: start a new one.
    }
    return undefined;
}

/** Where a persistent supervisor writes its output (the kernels' start-up lines): beside the state file. */
export function supervisorLogFile(stateFile: string): string {
    return stateFile.replace(/(\.json)?$/, '.log');
}

/** Writes the state file, readable by this user only (it holds the token). */
export function writeSupervisorState(stateFile: string, endpoint: SupervisorEndpoint): void {
    mkdirSync(dirname(stateFile), { recursive: true });
    writeFileSync(stateFile, JSON.stringify(endpoint), { mode: 0o600 });
}

// themisto is the kernel supervisor: it's the only process in this system
// that ever links a native ZMQ
// binding. It spawns/owns `elara` kernel processes, speaks ZMQ to
// each of them, and re-exposes sessions over plain HTTP (lifecycle) +
// WebSocket (execute/interrupt/message streaming) -- so Electron/VS Code's
// process, where this class runs, never needs a native dependency at all.
//
// Every request carries the token the supervisor printed in its ready line
// (native/src/themisto/access.hpp): the API is reachable by any program on
// this machine, and it runs code.
//
// Persistent mode (SessionManagerOptions.persistent): the supervisor is
// started detached, outlives this process, and is found again through a
// state file by the next SessionManager with the same stateFile -- so a
// window reload (Electron, VS Code) does not lose running sessions. It stops
// itself after idleShutdownMinutes without any client.
export class SupervisorClient {
    private child: ChildProcess | undefined;
    private readyPromise: Promise<SupervisorEndpoint> | undefined;
    private readonly logger: Logger;
    private readonly forwardKernelOutput: boolean;
    private readonly persistent: PersistentSupervisorOptions | undefined;
    private readonly busyHelper: boolean;
    // Of its command line
    private readonly args: string[];
    // The supervisor's stderr is where every kernel's start-up output ends up
    // ([elara] ..., [carpo] ...). It is kept, not printed, unless asked for,
    // and attached to the error when a kernel fails to start or exits
    // unexpectedly.
    private readonly recentOutput: { text: string; at: number }[] = [];

    constructor(logger: Logger, options: { forwardKernelOutput?: boolean; persistent?: PersistentSupervisorOptions | undefined; busyHelper?: boolean; args?: string[] } = {}) {
        this.logger = logger;
        this.forwardKernelOutput = options.forwardKernelOutput ?? false;
        this.persistent = options.persistent;
        this.busyHelper = options.busyHelper ?? true;
        this.args = options.args ?? [];
    }

    private sessionBody(options: Partial<EngineOptions>): Record<string, unknown> {
        return { ...buildSessionOptionsBody(options), ...(this.busyHelper ? {} : { busyHelper: false }) };
    }

    /** Whether the supervisor is meant to outlive this process. */
    get isPersistent(): boolean {
        return this.persistent !== undefined;
    }

    private rememberOutput(line: string): void {
        if (!line.trim()) return;
        this.recentOutput.push({ text: line, at: Date.now() });
        if (this.recentOutput.length > 200) this.recentOutput.shift();
    }

    /** The message plus what the kernels said just before, when that was not already printed. */
    private withKernelOutput(message: string): string {
        if (this.forwardKernelOutput || this.recentOutput.length === 0) return message;
        const all = this.recentOutput.map((line) => line.text);
        const notable = all.filter((line) => NOTABLE_OUTPUT.test(line));
        const lines = (notable.length > 0 ? notable : all).slice(-8);
        return `${message}\nKernel output:\n  ${lines.join('\n  ')}`;
    }

    /**
     * Why a running kernel exited, with the error lines the kernels printed in
     * the seconds before (`[elara] FATAL: ...`): without them the reason is only
     * an exit code. Every R kernel's lines carry the same label, so only recent,
     * error-like lines are added, and the reason is returned unchanged when there
     * are none (or when the output was already printed or goes to a log file).
     */
    describeKernelExit(reason: string): string {
        if (this.forwardKernelOutput) return reason;
        const since = Date.now() - KERNEL_EXIT_OUTPUT_WINDOW_MS;
        const lines = this.recentOutput.filter((line) => line.at >= since && NOTABLE_OUTPUT.test(line.text)).map((line) => line.text);
        return lines.length === 0 ? reason : `${reason}\nKernel output:\n  ${lines.slice(-8).join('\n  ')}`;
    }

    /** The running supervisor (started, or in persistent mode found, on first use). */
    endpoint(): Promise<SupervisorEndpoint> {
        if (!this.readyPromise) {
            this.readyPromise = this.startOrFind();
            this.readyPromise.catch(() => { this.readyPromise = undefined; });
        }
        return this.readyPromise;
    }

    private async startOrFind(): Promise<SupervisorEndpoint> {
        if (!this.persistent) return this.spawnSupervisor();

        const stateFile = this.persistent.stateFile;
        const known = readSupervisorState(stateFile);
        if (known && await this.isUsable(known)) {
            this.logger.info(`Reconnected to the supervisor (pid ${known.pid})`);
            return known;
        }
        mkdirSync(dirname(stateFile), { recursive: true });

        // One process starts the supervisor; another that finds it being started waits for its state file,
        // instead of starting a second one. The lock is a file made exclusively beside the state file; one
        // left by a starter that died (older than a minute) is taken over.
        const lockFile = `${stateFile}.lock`;
        const release = this.takeStartLock(lockFile);
        try {
            if (!release) {
                for (let waited = 0; waited < 15_000; waited += 250) {
                    await new Promise((resolve) => setTimeout(resolve, 250));
                    const theirs = readSupervisorState(stateFile);
                    if (theirs && await this.answers(theirs)) {
                        this.logger.info(`Connected to the supervisor another process started (pid ${theirs.pid})`);
                        return theirs;
                    }
                }
                throw new Error(`Another process is starting the supervisor (${lockFile}) but it has not come up`);
            }
            // started by another process while this one waited for the lock
            const started = readSupervisorState(stateFile);
            if (started && started.token !== known?.token && await this.answers(started)) {
                return started;
            }
            if (known && await this.answers(known)) {
                // an older one, with nothing running in it (else it is usable): this library's takes its place
                this.logger.info(`Replacing the supervisor of an older version (pid ${known.pid})`);
                await supervisorRequest(known, 'POST', '/shutdown').catch(() => undefined);
            }
            const endpoint = await this.spawnSupervisor();
            writeSupervisorState(stateFile, endpoint);
            return endpoint;
        } finally {
            release?.();
        }
    }

    // Takes the start lock: what releases it, or undefined when another process holds it.
    private takeStartLock(lockFile: string): (() => void) | undefined {
        try {
            closeSync(openSync(lockFile, 'wx'));
            return () => { try { unlinkSync(lockFile); } catch { /* gone already */ } };
        } catch (error) {
            if ((error as NodeJS.ErrnoException).code !== 'EEXIST') throw error;
            try {
                if (Date.now() - statSync(lockFile).mtimeMs > 60_000) {
                    unlinkSync(lockFile);
                    return this.takeStartLock(lockFile);
                }
            } catch { /* the lock went between the look and the removal: someone holds a fresh one */ }
            return undefined;
        }
    }

    // Whether a recorded supervisor is there and to be used: one of this version, or an older one that has sessions,
    // which are not to be lost (what only a newer one can do then fails, saying so).
    private async isUsable(endpoint: SupervisorEndpoint): Promise<boolean> {
        if (!await this.answers(endpoint)) return false;
        const about = await supervisorRequest(endpoint, 'GET', '/').catch(() => undefined);
        if ((about?.body?.api ?? 1) >= API_VERSION) return true;
        const listed = await supervisorRequest(endpoint, 'GET', '/sessions').catch(() => undefined);
        if (listed?.body?.sessions?.length === 0) return false;
        this.logger.warn(`The running supervisor (pid ${endpoint.pid}) is of an older version of Jovian; it is replaced once it has no sessions left`);
        return true;
    }

    // Whether a recorded supervisor is still there and takes its token.
    private answers(endpoint: SupervisorEndpoint): Promise<boolean> {
        return supervisorRequest(endpoint, 'GET', '/sessions', undefined, 3000).then(({ status }) => status === 200, () => false);
    }

    private spawnSupervisor(): Promise<SupervisorEndpoint> {
        return new Promise((resolve, reject) => {
            const exePath = supervisorExecutable();
            this.logger.debug(`Spawning supervisor process from: ${exePath}`);

            // Its standard input is a pipe from this process, which the system closes when this process ends, killed or
            // not: it then ends too. (On Windows Node sees to that, with a job object.)
            const tied = !this.persistent && process.platform !== 'win32';
            const args = [
                ...(this.persistent ? ['--idle-shutdown-minutes', String(this.persistent.idleShutdownMinutes)] : []),
                ...(tied ? ['--end-with-stdin'] : []),
                ...this.args
            ];
            // Persistent: its output (the kernels' start-up lines) goes to a
            // log file beside the state file instead of a pipe, which would
            // outlive this process (and, on Windows, trips libuv when a
            // process exits with such a pipe still open).
            const logFd = this.persistent ? openSync(supervisorLogFile(this.persistent.stateFile), 'a') : undefined;
            // The R kernel's log (ELARA_LOG_LEVEL) in full when its output is shown, unless set already.
            const env = this.forwardKernelOutput && !process.env.ELARA_LOG_LEVEL ? { ...process.env, ELARA_LOG_LEVEL: 'debug' } : process.env;
            const child = spawn(exePath, args, {
                env,
                stdio: [tied ? 'pipe' : 'ignore', 'pipe', logFd ?? 'pipe'],
                windowsHide: true,
                // Persistent: its own process group, so it is not taken down
                // with this process (Ctrl+C in a terminal, a window reload).
                detached: this.persistent !== undefined
            });
            this.child = child;
            child.stdin?.on('error', () => undefined); // (it ended first)

            if (logFd !== undefined) closeSync(logFd);
            if (child.stderr) {
                createInterface({ input: child.stderr }).on('line', (line) => {
                    this.rememberOutput(line);
                    if (this.forwardKernelOutput) process.stderr.write(`${line}\n`);
                });
            }

            const rl = createInterface({ input: child.stdout! });
            const onLine = (line: string) => {
                let message: { type?: string; httpPort?: number; wsPort?: number; token?: string; pid?: number };
                try {
                    message = JSON.parse(line);
                } catch {
                    return;
                }
                if (message.type === 'supervisorReady' && typeof message.httpPort === 'number' && typeof message.wsPort === 'number') {
                    cleanup();
                    this.logger.info(`Supervisor ready (pid ${child.pid})`, { httpPort: message.httpPort, wsPort: message.wsPort });
                    if (this.persistent) {
                        // Nothing more comes on stdout; let go of the pipe
                        // and the process, which must not keep this one alive.
                        rl.close();
                        child.stdout?.destroy();
                        child.unref();
                    }
                    resolve({
                        httpBase: `http://127.0.0.1:${message.httpPort}`,
                        wsBase: `ws://127.0.0.1:${message.wsPort}`,
                        token: message.token ?? '',
                        pid: message.pid ?? child.pid ?? 0
                    });
                }
            };
            const onExit = (code: number | null) => {
                cleanup();
                reject(new Error(`Supervisor process exited before it was ready (code ${code})`));
            };
            const cleanup = () => {
                rl.off('line', onLine);
                child.off('exit', onExit);
            };

            rl.on('line', onLine);
            child.once('error', (error) => { cleanup(); reject(error); });
            child.once('exit', onExit);
        });
    }

    /** Creates a session; `used`: what it runs with, the runtime the supervisor found included. */
    async createSession(options: EngineOptions): Promise<{ info: SessionConnectionInfo; used: Partial<EngineOptions> }> {
        const endpoint = await this.endpoint();

        // (it may take long: a session waits for an install into its library to finish)
        const answer = await supervisorRequest(endpoint, 'POST', '/sessions', this.sessionBody(options));
        const body = answer.body as CreateSessionResponse | undefined;
        if (answer.status !== 200 || !body?.sessionId) {
            throw new Error(this.withKernelOutput(body?.error ?? `Supervisor failed to create session (HTTP ${answer.status})`));
        }

        return {
            info: { sessionId: body.sessionId, httpBase: endpoint.httpBase, wsBase: endpoint.wsBase, token: endpoint.token },
            used: givenOptions(body.options)
        };
    }

    /** Has the supervisor install packages (`r`, `python`) or make a `python-environment`: see supervisor-http.ts. */
    async install<Result, Progress = never>(what: string, request: object, listener: InstallListener<Progress>): Promise<Result> {
        try {
            return await install<Result, Progress>(await this.endpoint(), what, request, listener);
        } catch (error) {
            // the packages session's R did not start: with what it said, as for any session
            if ((error as Error).name === 'KernelStart') throw new Error(this.withKernelOutput((error as Error).message));
            throw error;
        }
    }

    /** Every session the supervisor has (all of them: it does not know which client created which). */
    async listSessions(): Promise<SupervisorSessionInfo[]> {
        const endpoint = await this.endpoint();
        const { status, body } = await supervisorRequest(endpoint, 'GET', '/sessions');
        if (status !== 200) throw new Error(`Could not list the supervisor's sessions (HTTP ${status})`);
        return (body as { sessions: SupervisorSessionInfo[] }).sessions;
    }

    /** Connection details for a session that already exists in the supervisor. */
    async connectionFor(sessionId: string): Promise<SessionConnectionInfo> {
        const endpoint = await this.endpoint();
        return { sessionId, httpBase: endpoint.httpBase, wsBase: endpoint.wsBase, token: endpoint.token };
    }

    async stopSession(info: SessionConnectionInfo): Promise<void> {
        try {
            await supervisorRequest(info, 'DELETE', `/sessions/${info.sessionId}`);
        } catch (error) {
            this.logger.warn(`Failed to gracefully stop session ${info.sessionId} via supervisor`, error);
        }
    }

    /**
     * Replaces a session's kernel process in place (SessionRegistry::
     * restartSession() on the native side stops the old kernel, spawns a
     * fresh one, and re-registers it under the *same* session id) -- so
     * unlike stopSession(), nothing about `info` changes here. Works both
     * to recover a crashed session and, same as Jupyter's "Restart Kernel",
     * to reset a healthy one.
     *
     * `options`, if given, replaces the R installation this session's next
     * kernel process launches with (rHome/rPath/etc) instead of reusing
     * whatever it was created with -- e.g. switching from R 4.4 to R 4.6
     * for an existing notebook connection on the fly, without needing to
     * close this session and create a new one just to pick a different R.
     */
    async restartSession(info: SessionConnectionInfo, options?: Partial<EngineOptions>): Promise<Partial<EngineOptions>> {
        const answer = await supervisorRequest(info, 'POST', `/sessions/${info.sessionId}/restart`, options && this.sessionBody(options));
        const body = answer.body as CreateSessionResponse | undefined;
        if (answer.status !== 200 || !body?.sessionId) {
            throw new Error(body?.error ?? `Supervisor failed to restart session ${info.sessionId} (HTTP ${answer.status})`);
        }
        return givenOptions(body.options);
    }

    /**
     * Stops the supervisor for good: in persistent mode it is asked to shut
     * down (stopping every session it still has) and forgotten; otherwise
     * it is asked too -- it has R processes of its own to end -- and killed
     * if it takes long.
     */
    async shutdown(): Promise<void> {
        if (!this.persistent) {
            const child = this.child;
            if (child && child.exitCode === null && child.signalCode === null) {
                const exited = new Promise<void>((resolve) => child.once('exit', () => resolve()));
                let timer: ReturnType<typeof setTimeout> | undefined;
                const tooLong = new Promise<void>((resolve) => { timer = setTimeout(resolve, 5000); });
                const asked = this.readyPromise?.then((endpoint) => supervisorRequest(endpoint, 'POST', '/shutdown')).catch(() => undefined);
                await Promise.race([Promise.all([asked, exited]), tooLong]);
                clearTimeout(timer);
                this.kill(true);
            }
            return;
        }
        const endpoint = readSupervisorState(this.persistent.stateFile) ?? (this.readyPromise ? await this.readyPromise.catch(() => undefined) : undefined);
        if (endpoint) {
            try {
                await supervisorRequest(endpoint, 'POST', '/shutdown');
            } catch (error) {
                this.logger.warn('Could not ask the supervisor to shut down', error);
            }
        }
        try {
            rmSync(this.persistent.stateFile, { force: true });
        } catch {
            // Already gone.
        }
        this.readyPromise = undefined;
    }

    /**
     * Skips graceful per-session shutdown -- only for cleanup on the way out.
     * `expected` is the normal end of stopAll(), after every session was
     * stopped: not worth a warning. A persistent supervisor is left running
     * (that is its point); use shutdown() to stop it.
     */
    kill(expected = false): void {
        if (this.persistent) return;
        if (this.child && !this.child.killed && this.child.exitCode === null) {
            const message = `Force-killing supervisor process (pid ${this.child.pid})`;
            if (expected) this.logger.debug(message);
            else this.logger.warn(message);
            this.child.kill();
        }
    }
}
