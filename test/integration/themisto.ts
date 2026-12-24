// Starts the real supervisor by itself, as an administrator would, and talks to it over plain HTTP and WebSockets.
import { spawn, type ChildProcess } from 'node:child_process';
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createInterface } from 'node:readline';
import { discoverRHome } from '../../dist/lib/session/runtimes.js';

const RELEASE = join(dirname(fileURLToPath(import.meta.url)), '../../dist/native/Release');
const suffix = process.platform === 'win32' ? '.exe' : '';
export const THEMISTO = join(RELEASE, `themisto${suffix}`);
export const ELARA = join(RELEASE, `elara${suffix}`);
export const R_HOME = await discoverRHome();
export const canRun = existsSync(THEMISTO) && existsSync(ELARA) && Boolean(R_HOME);
export const TOKEN = 'a-token-for-the-integration-tests';

/** A folder that is gone when the process ends. */
export function temporaryFolder(): string {
    const folder = mkdtempSync(join(tmpdir(), 'themisto-it-'));
    process.on('exit', () => {
        try {
            rmSync(folder, { recursive: true, force: true });
        } catch {
            // still in use: the system's to clean up
        }
    });
    return folder;
}

/** A JUPYTER_PATH with the kernelspec "test-r": Elara, started the way any Jupyter kernel is (a connection file). */
export function jupyterPath(): string {
    const folder = temporaryFolder();
    const spec = join(folder, 'kernels', 'test-r');
    mkdirSync(spec, { recursive: true });
    const argv = [ELARA, '-f', '{connection_file}', '--r-home', R_HOME!];
    if (process.platform === 'win32') argv.push('--r-path', join(R_HOME!, 'bin', 'x64'));
    const env = process.platform === 'win32' ? {} : { [process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH']: `${R_HOME}/lib` };
    writeFileSync(join(spec, 'kernel.json'), JSON.stringify({ argv, env, display_name: 'Test R', language: 'R', interrupt_mode: 'message' }));
    writeFileSync(join(spec, 'logo-64x64.png'), 'not really a picture');
    return folder;
}

/** A copy of the supervisor with none of Jovian's kernels beside it. */
export function themistoAlone(): string {
    const folder = temporaryFolder();
    for (const file of readdirSync(RELEASE)) {
        if (file.endsWith('.dll') || file === `themisto${suffix}` || /\.(so|dylib)/.test(file)) copyFileSync(join(RELEASE, file), join(folder, file));
    }
    return join(folder, `themisto${suffix}`);
}

export interface Ready {
    httpPort: number;
    wsPort: number;
    token: string;
    url?: string;
}

export class Themisto {
    readonly http: string;
    readonly ws: string;
    readonly ready: Ready;
    private readonly child: ChildProcess;
    private readonly output: string[];
    private constructor(ready: Ready, child: ChildProcess, output: string[]) {
        this.ready = ready;
        this.child = child;
        this.output = output;
        this.http = `http://127.0.0.1:${ready.httpPort}`;
        this.ws = `ws://127.0.0.1:${ready.wsPort}`;
    }

    get log(): string {
        return this.output.join('\n');
    }

    /** Rejects with what it printed when it exits instead of getting ready. */
    static async start(args: string[] = [], env: Record<string, string> = {}, exe = THEMISTO): Promise<Themisto> {
        const child = spawn(exe, args, {
            env: { ...process.env, JOVIAN_SUPERVISOR_TOKEN: TOKEN, ...env },
            stdio: ['ignore', 'pipe', 'pipe'],
            windowsHide: true
        });
        const output: string[] = [];
        createInterface({ input: child.stderr! }).on('line', (line) => output.push(line));
        const ready = await new Promise<Ready>((resolve, reject) => {
            const timer = setTimeout(() => {
                child.kill();
                reject(new Error(`no ready line: ${output.join('\n')}`));
            }, 30_000);
            createInterface({ input: child.stdout! }).on('line', (line) => {
                if (!line.includes('supervisorReady')) return;
                clearTimeout(timer);
                resolve(JSON.parse(line) as Ready);
            });
            child.once('close', (code) => {
                clearTimeout(timer);
                reject(new Error(`exited with ${code}: ${output.join('\n')}`));
            });
        });
        return new Themisto(ready, child, output);
    }

    fetch(path: string, init: RequestInit & { token?: string } = {}): Promise<Response> {
        const { token = TOKEN, headers, ...rest } = init;
        return fetch(this.http + path, { redirect: 'manual', ...rest, headers: { ...(token ? { authorization: `Bearer ${token}` } : {}), ...(headers as Record<string, string>) } });
    }

    /** The JSON of a request that must succeed. */
    async json<T = any>(path: string, method = 'GET', body?: unknown): Promise<T> {
        const response = await this.fetch(path, { method, ...(body === undefined ? {} : { body: JSON.stringify(body) }) });
        const text = await response.text();
        if (!response.ok) throw new Error(`${method} ${path}: ${response.status} ${text}`);
        return (text ? JSON.parse(text) : undefined) as T;
    }

    createR(): Promise<{ sessionId: string }> {
        return this.json('/sessions', 'POST', {
            kernelType: 'r',
            rHome: R_HOME,
            rPath: process.platform === 'win32' ? join(R_HOME!, 'bin', 'x64') : join(R_HOME!, 'bin')
        });
    }

    async stop(): Promise<void> {
        if (this.child.exitCode !== null) return;
        const closed = new Promise((resolve) => this.child.once('close', resolve));
        await this.fetch('/shutdown', { method: 'POST' }).catch(() => undefined);
        const timer = setTimeout(() => this.child.kill(), 10_000);
        await closed;
        clearTimeout(timer);
    }
}

/** A WebSocket whose frames can be waited for. */
export class Socket {
    readonly frames: any[] = [];
    readonly opened: Promise<void>;
    readonly closed: Promise<{ code: number; reason: string }>;
    private readonly ws: WebSocket;
    private wake: (() => void)[] = [];

    constructor(url: string, headers: Record<string, string> = {}) {
        // Node's WebSocket takes headers, which the DOM's type does not know
        this.ws = new (WebSocket as unknown as new (url: string, options: object) => WebSocket)(url, { headers });
        this.ws.binaryType = 'arraybuffer';
        this.opened = new Promise((resolve, reject) => {
            this.ws.addEventListener('open', () => resolve());
            this.ws.addEventListener('error', () => reject(new Error('the WebSocket was refused')));
        });
        this.opened.catch(() => undefined);
        this.closed = new Promise((resolve) => this.ws.addEventListener('close', (event) => resolve({ code: event.code, reason: event.reason })));
        this.ws.addEventListener('message', (event) => {
            // Themisto's own protocol may put several small frames in one message, a line each
            if (typeof event.data === 'string') this.frames.push(...event.data.split('\n').map((line) => JSON.parse(line)));
            else this.frames.push(event.data);
            for (const wake of this.wake.splice(0)) wake();
        });
    }

    send(frame: unknown): void {
        this.ws.send(JSON.stringify(frame));
    }

    close(): Promise<unknown> {
        this.ws.close();
        return this.closed;
    }

    async waitFor(test: (frame: any) => boolean, what = 'a frame', timeout = 20_000): Promise<any> {
        const end = Date.now() + timeout;
        for (let seen = 0; ;) {
            for (; seen < this.frames.length; seen++) if (test(this.frames[seen])) return this.frames[seen];
            const left = end - Date.now();
            if (left <= 0) throw new Error(`${what} did not come; got ${JSON.stringify(this.frames).slice(0, 2000)}`);
            await new Promise<void>((resolve) => {
                const timer = setTimeout(resolve, left);
                this.wake.push(() => {
                    clearTimeout(timer);
                    resolve();
                });
            });
        }
    }

    /** Sends a request in Jupyter's form. */
    request(msgType: string, content: object, id: string, channel = 'shell'): void {
        const header = { msg_id: id, msg_type: msgType, username: 'test', session: 'test', date: new Date().toISOString(), version: '5.3' };
        this.send({ channel, header, parent_header: {}, metadata: {}, content, buffers: [] });
    }

    /** The reply to `id` and the end of its output, which come on different channels, in either order. */
    async finished(id: string): Promise<any> {
        const parent = (frame: any) => (frame.parent_msg_id ?? frame.parent_header?.msg_id) === id;
        const type = (frame: any) => frame.msg_type ?? frame.header?.msg_type;
        await this.waitFor((frame) => parent(frame) && type(frame) === 'status' && frame.content.execution_state === 'idle', `the end of ${id}`);
        return this.waitFor((frame) => parent(frame) && type(frame) === 'execute_reply', `the reply to ${id}`);
    }

    /** The text output of `id`, in either protocol. */
    output(id: string): string {
        return this.frames
            .filter((frame) => (frame.parent_msg_id ?? frame.parent_header?.msg_id) === id && (frame.msg_type ?? frame.header?.msg_type) === 'stream')
            .map((frame) => frame.content.text)
            .join('');
    }
}
