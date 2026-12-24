// The kernel of the notebook that is open: started with the first cell that is run, and told to the interface as a state.
import { KernelConnection, type KernelMessage } from './connection.ts';
import { type Completions, completionsOf, toCharacters } from './completion.ts';
import { type Cell, mayFail, type MimeBundle, type Notebook } from './notebook.ts';
import { changeKernel, endSession, findSession, interruptKernel, moveSession, openSession, kernelTable, kernelVariables, restartKernel, type TablePage, type Variables } from './server.ts';

export interface KernelState {
    /** The kernelspec's name, once one is chosen. */
    readonly name: string | undefined;
    readonly status: 'none' | 'starting' | 'idle' | 'busy' | 'restarting' | 'lost' | 'ended';
    /** Counts how often it was done with code: its variables may be others now. */
    readonly round: number;
}

export class Kernel {
    private readonly path: string;
    private readonly notebook: Notebook;
    private readonly onError: (error: unknown) => void;
    private readonly listeners = new Set<() => void>();
    private state: KernelState;
    private session: Promise<{ sessionId: string; kernelId: string }> | undefined;
    private connection: KernelConnection | undefined;
    /** Done once the server has shut down the kernel that we asked it to. */
    private ending: Promise<unknown> | undefined;
    private received: KernelMessage[] = [];
    /**
     * After a lost connection: once this request is answered and its output is over, so it is for all sent before it --
     * or their answers were lost. (Both: replies and output come on ways of their own, and either may be ahead.)
     */
    private check: { id: string; asked: string[]; replied: boolean; settled: boolean } | undefined;
    /** Questions that no cell asks: completion and help. They don't make the kernel look busy. */
    private readonly aside = new Map<string, { answer: (content: Record<string, unknown>) => void; replied: boolean; settled: boolean }>();
    /** The requests it works on. (An interrupt is one of its own, and over before the cell is) */
    private readonly working = new Set<string>();
    private closed = false;
    /** Code has run since `round` was last counted. */
    private ran = false;
    /** Help that code asked for: `mean?`, in Python. */
    onHelp: (help: MimeBundle) => void = () => undefined;

    constructor(path: string, notebook: Notebook, name: string | undefined, onError: (error: unknown) => void) {
        this.path = path;
        this.notebook = notebook;
        this.onError = onError;
        this.state = { name, status: 'none', round: 0 };
        // One that is running already, as after the page was reloaded: its variables are still there
        findSession(path).then((found) => {
            if (!found || this.session || this.closed) return;
            this.session = Promise.resolve(found);
            this.set({ name: found.kernelName });
            this.connect(found.kernelId);
        }).catch(onError);
    }

    readonly current = (): KernelState => this.state;
    readonly subscribe = (listener: () => void): (() => void) => {
        this.listeners.add(listener);
        return () => void this.listeners.delete(listener);
    };

    private set(changes: Partial<KernelState>): void {
        this.state = { ...this.state, ...changes };
        for (const listener of this.listeners) listener();
    }

    private connect(kernelId: string): void {
        this.connection?.close();
        this.check = undefined;
        this.aside.clear();
        this.working.clear();
        let lost = false;
        const connection = this.connection = new KernelConnection(kernelId, (message) => {
            // Many come at once: the page is drawn once for all of them
            if (this.received.push(message) === 1) setTimeout(() => this.take(), 30);
        }, (state) => {
            if (state === 'lost') {
                lost = true;
                this.set({ status: 'lost' });
                this.look(connection);
            } else if (state === 'open') {
                const asked = lost ? this.notebook.pending : [];
                lost = false;
                // One that works, for an earlier page say, answers only when it is done
                if (this.state.status !== 'starting' && this.state.status !== 'restarting') this.set({ status: 'busy' });
                this.check = { id: connection.send('kernel_info_request', {}), asked, replied: false, settled: false };
            }
        });
    }

    private take(): void {
        for (const message of this.received.splice(0)) {
            const { msg_type: type } = message.header;
            const parent = message.parent_header.msg_id ?? '';
            const aside = this.aside.get(parent);
            if (aside) {
                if (type.endsWith('_reply')) {
                    aside.replied = true;
                    aside.answer(message.content);
                } else if (type === 'status' && message.content.execution_state === 'idle') {
                    aside.settled = true;
                }
                if (aside.replied && aside.settled) this.aside.delete(parent);
                continue;
            }
            if (type === 'execute_reply' && Array.isArray(message.content.payload)) {
                for (const { source, data } of message.content.payload as { source?: string; data?: MimeBundle }[]) {
                    if (source === 'page' && data) this.onHelp(data);
                }
            }
            if (type === 'execute_input') this.ran = true;
            if (type === 'status') this.status(String(message.content.execution_state), parent);
            // Its last word. Jupyter says no more than that, and leaves the connection open. (One that we change ends, too)
            if (type === 'shutdown_reply' && message.content.restart === false && this.state.status !== 'starting') this.status('dead', parent);
            this.notebook.receive(message);
            if (this.check && message.parent_header.msg_id === this.check.id) {
                if (type === 'kernel_info_reply') {
                    this.check.replied = true;
                    this.working.clear();
                    this.ran = false;
                    this.set({ status: 'idle', round: this.state.round + 1 });
                } else if (type === 'status' && message.content.execution_state === 'idle') {
                    this.check.settled = true;
                }
                if (this.check.replied && this.check.settled) {
                    this.notebook.forget(this.check.asked);
                    this.check = undefined;
                }
            }
        }
    }

    private status(said: string, request: string): void {
        if (said === 'idle' || said === 'busy') {
            if (said === 'busy') this.working.add(request);
            else this.working.delete(request);
            const status = this.working.size > 0 || this.check && !this.check.replied ? 'busy' : 'idle';
            if (status === 'busy' && said === 'idle') return;
            const over = status === 'idle' && this.ran;
            if (over) this.ran = false;
            if (over || this.state.status !== status) this.set({ status, ...(over && { round: this.state.round + 1 }) });
        } else if (said === 'dead' || said === 'restarting' || said === 'autorestarting') {
            // What it was asked is not answered any more
            this.working.clear();
            this.notebook.forget();
            const before = this.state.status;
            this.set({ status: said === 'dead' ? 'ended' : 'restarting' });
            // (a moment later: who shuts it down has it stopped first, and then off the list)
            const { connection } = this;
            if (said === 'dead') setTimeout(() => this.look(connection), 500);
            // (one that we restart says so, too)
            if (before !== 'restarting' && before !== 'ended') {
                this.onError(new Error(`The kernel stopped unexpectedly, and its variables are lost. ${said === 'dead' ? 'Restart it to go on.' : 'It is being started again.'}`));
            }
        }
    }

    private start(): Promise<{ sessionId: string; kernelId: string }> {
        return this.session ??= (async () => {
            const { name } = this.state;
            if (!name) throw new Error('Choose a kernel first, at the top right.');
            this.set({ status: 'starting' });
            // (until then, the server would give us the one that ends)
            await this.ending;
            const session = await openSession(this.path, name);
            if (!this.closed) {
                this.set({ name: session.kernelName });
                this.connect(session.kernelId);
            }
            return session;
        })().catch((error: unknown) => {
            this.session = undefined;
            this.set({ status: 'none' });
            throw error;
        });
    }

    /** `part`: instead of the whole text of a cell. */
    async run(cellIds: string[], part?: string): Promise<void> {
        try {
            await this.start();
            if (this.state.status === 'ended') throw new Error('The kernel has ended. Restart it to go on.');
            for (const id of cellIds) {
                const cell = this.notebook.current().find((one) => one.id === id);
                if (cell?.type !== 'code' || !cell.source.trim() || !this.connection) continue;
                this.notebook.sent(id, this.connection.send('execute_request', {
                    code: part ?? cell.source, silent: false, store_history: true, user_expressions: {}, allow_stdin: true, stop_on_error: !mayFail(cell)
                }));
            }
        } catch (error) {
            this.onError(error);
        }
    }

    /** What code that runs has asked for, as with input(). */
    answer(cellId: string, value: string): void {
        const question = this.notebook.answered(cellId, value);
        if (question) this.connection?.send('input_reply', { status: 'ok', value }, question.header);
    }

    /** Undefined when there is no answer: a kernel that works would give it only when it is done, so it isn't asked. */
    private ask(type: string, content: Record<string, unknown>): Promise<Record<string, unknown> | undefined> {
        const { connection } = this;
        if (!connection || this.state.status !== 'idle') return Promise.resolve(undefined);
        return new Promise((resolve) => {
            const id = connection.send(type, content);
            this.aside.set(id, { answer: resolve, replied: false, settled: false });
            setTimeout(resolve, 5000);
        });
    }

    async complete(code: string, at: number): Promise<Completions | undefined> {
        const reply = await this.ask('complete_request', { code, cursor_pos: toCharacters(code, at) });
        return reply && completionsOf(code, reply);
    }

    /** What the kernel tells of the name at `at`; a text when it can't. */
    async help(code: string, at: number): Promise<MimeBundle | string> {
        const { status } = this.state;
        if (status === 'none') return 'Help comes from the kernel, which starts with the first cell that you run.';
        if (status !== 'idle') return 'The kernel is not free. Ask again when it is.';
        // After "name(", it is the name that is meant: not every kernel looks before the bracket
        const end = at - (/[\p{L}\w.](\(\s*)$/u.exec(code.slice(0, at))?.[1]?.length ?? 0);
        const reply = await this.ask('inspect_request', { code, cursor_pos: toCharacters(code, end), detail_level: 0 });
        return reply?.found === true ? reply.data as MimeBundle : 'There is no help for this.';
    }

    /** The variables, or undefined where there is no kernel to ask or no Themisto to ask it. */
    async variables(): Promise<Variables | undefined> {
        return this.session && this.state.status === 'idle' ? kernelVariables((await this.session).kernelId) : undefined;
    }

    /** Rows of a table, from 1. In Stata, whose one table has no name, `column` picks one of its variables. */
    async table(start: number, count: number, which: { name?: string; column?: string }): Promise<TablePage> {
        if (!this.session) throw new Error('The kernel does not run.');
        return kernelTable((await this.session).kernelId, start, count, which);
    }

    /** The connection anew, as after a sleep. */
    async reconnect(): Promise<void> {
        if (this.session) this.connect((await this.session).kernelId);
    }

    async interrupt(): Promise<void> {
        try {
            if (!this.session) return;
            const asking = (): Cell[] => this.notebook.current().filter((cell) => cell.question);
            const before = new Set(asking().map((cell) => cell.question));
            await interruptKernel((await this.session).kernelId);
            // Our own kernels notice it only once they have an answer: any will do
            setTimeout(() => {
                for (const cell of asking()) if (before.has(cell.question)) this.answer(cell.id, '');
            }, 700);
        } catch (error) {
            this.onError(error);
        }
    }

    /** Whether there is still a kernel to go back to: someone may have shut it down, on the start page or elsewhere. */
    private look(connection: KernelConnection | undefined): void {
        findSession(this.path).then((found) => {
            if (found || !connection || this.connection !== connection || this.closed) return;
            this.gone();
            this.onError(new Error('The kernel was shut down. The next cell that you run starts a new one.'));
        }, () => undefined);
    }

    /** There is no kernel now: as before the first cell. */
    private gone(): void {
        this.connection?.close();
        this.connection = undefined;
        this.session = undefined;
        // (its last words, not taken yet: they would make it look ended)
        this.received = [];
        this.check = undefined;
        this.aside.clear();
        this.working.clear();
        this.notebook.forget();
        this.set({ status: 'none' });
    }

    async shutDown(): Promise<void> {
        if (!this.session) return;
        try {
            const { sessionId } = await this.session;
            // (first: that it ends is no surprise then)
            this.gone();
            const ended = endSession(sessionId);
            this.ending = ended.catch(() => undefined);
            await ended;
        } catch (error) {
            this.onError(error);
        }
    }

    async restart(): Promise<void> {
        if (!this.session) return;
        try {
            const { kernelId } = await this.session;
            this.set({ status: 'restarting' });
            await restartKernel(kernelId);
            this.notebook.forget();
            this.connect(kernelId);
        } catch (error) {
            this.set({ status: 'ended' });
            this.onError(error);
        }
    }

    /** Another kernel for the notebook; when one runs, it is ended. */
    async choose(name: string): Promise<void> {
        if (name === this.state.name) return;
        const before = this.session;
        this.set({ name });
        if (!before) return;
        try {
            const { sessionId } = await before;
            this.set({ status: 'starting' });
            const kernelId = await changeKernel(sessionId, name);
            this.session = Promise.resolve({ sessionId, kernelId });
            this.notebook.forget();
            this.connect(kernelId);
        } catch (error) {
            this.set({ status: 'ended' });
            this.onError(error);
        }
    }

    /** The notebook is to be at `path`: whoever opens it there finds this kernel. */
    async moved(path: string): Promise<void> {
        if (this.session) await moveSession((await this.session).sessionId, path);
    }

    /** The page lets go of it; it runs on. */
    close(): void {
        this.closed = true;
        this.connection?.close();
    }
}
