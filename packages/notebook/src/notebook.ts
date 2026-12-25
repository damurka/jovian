// A notebook that is open: its cells, their outputs, and what the kernel says about them. No interface in here.
import type { KernelMessage } from './connection.ts';

export type MimeBundle = Record<string, unknown>;

/** What a file holds of an output besides what is shown is kept with it, to be written back. */
export type Output =
    | { type: 'stream'; name: string; text: string; /** Only its end is left. */ cut?: boolean }
    /** `count`: of a cell's result; other displays have none. */
    | { type: 'data'; data: MimeBundle; metadata?: MimeBundle; count?: number | null; displayId?: string }
    | { type: 'error'; name: string; value: string; traceback: readonly string[] }
    /** One this page does not know. */
    | { type: 'other'; raw: Record<string, unknown> };

export type CellType = 'code' | 'markdown' | 'raw';

/** Running code waits for the reader to type something. */
export interface Question {
    readonly prompt: string;
    readonly password: boolean;
    /** Of the kernel's message: the answer names it. */
    readonly header: KernelMessage['header'];
}

export interface Cell {
    /** The page's own; `fileId` is the one in the file, if it has any. */
    readonly id: string;
    readonly fileId?: string;
    readonly type: CellType;
    readonly source: string;
    readonly outputs: readonly Output[];
    readonly count: number | null;
    readonly state: 'idle' | 'waiting' | 'running';
    readonly question?: Question | undefined;
    /** How long it ran, in ms, when it did so here. */
    readonly took?: number | undefined;
    /** It waited, and was not run because one before it failed. */
    readonly skipped?: boolean | undefined;
    readonly metadata: MimeBundle;
    readonly attachments?: Record<string, MimeBundle>;
}

interface Execution {
    cellId: string;
    /** The kernel's reply is there. */
    replied: boolean;
    /** The kernel has said that all of the output is. */
    settled: boolean;
    /** clear_output(wait=True): the next output takes the place of those there. */
    clearNext: boolean;
    /** When it began to run. */
    began?: number;
}

/** What undoing (or redoing) an arrangement of the cells goes back to, and what it was changed into. */
interface Step {
    to: readonly Cell[];
    from: readonly Cell[];
}

/** As much of one stream as is kept: the page would stand still over more. */
export const MOST_TEXT = 300_000;

/** In a file, text is a string or a list of lines. */
export const joined = (text: unknown): string => Array.isArray(text) ? text.join('') : typeof text === 'string' ? text : '';

/** A mime bundle with its texts in one piece; JSON stays what it is. */
const bundleOf = (data: unknown): MimeBundle => Object.fromEntries(Object.entries((data ?? {}) as MimeBundle)
    .map(([type, value]) => [type, Array.isArray(value) && !/[/+]json$/.test(type) ? joined(value) : value]));

const shortened = (stream: Output & { type: 'stream' }): Output =>
    stream.text.length > MOST_TEXT ? { ...stream, text: stream.text.slice(-MOST_TEXT), cut: true } : stream;

/** As Jupyter writes a text: a list of its lines, so that a change of one is a change of one in the file. */
const linesOf = (text: string): string[] => text === '' ? [] : text.split(/(?<=\n)/);

const errorOf = (content: Record<string, unknown>): Output => ({
    type: 'error', name: String(content.ename ?? ''), value: String(content.evalue ?? ''),
    traceback: Array.isArray(content.traceback) ? content.traceback.map(String) : []
});

/** As the message or the file has it: display_data and execute_result. */
function dataOf(raw: Record<string, unknown>, result: boolean): Output & { type: 'data' } {
    const metadata = raw.metadata as MimeBundle | undefined;
    return {
        type: 'data', data: bundleOf(raw.data),
        ...(metadata && Object.keys(metadata).length > 0 && { metadata }),
        ...(result && { count: (raw.execution_count as number | null | undefined) ?? null })
    };
}

function outputOf(raw: Record<string, unknown>): Output {
    switch (raw.output_type) {
        case 'stream': return { type: 'stream', name: String(raw.name ?? 'stdout'), text: joined(raw.text) };
        case 'display_data': return dataOf(raw, false);
        case 'execute_result': return dataOf(raw, true);
        case 'error': return errorOf(raw);
        default: return { type: 'other', raw };
    }
}

function outputToFile(output: Output): Record<string, unknown> {
    switch (output.type) {
        case 'stream': return { output_type: 'stream', name: output.name, text: linesOf(output.text) };
        case 'error': return { output_type: 'error', ename: output.name, evalue: output.value, traceback: output.traceback };
        case 'data': return {
            ...(output.count === undefined ? { output_type: 'display_data' } : { output_type: 'execute_result', execution_count: output.count }),
            data: Object.fromEntries(Object.entries(output.data).map(([type, value]) =>
                [type, typeof value === 'string' && /^text\/|^image\/svg|javascript$/.test(type) ? linesOf(value) : value])),
            metadata: output.metadata ?? {}
        };
        case 'other': return output.raw;
    }
}

/** 32 characters. (crypto.randomUUID is only there over https and on localhost) */
const randomId = (): string => Array.from(crypto.getRandomValues(new Uint8Array(16)), (byte) => byte.toString(16).padStart(2, '0')).join('');

let made = 0;
const newCellId = (): string => `cell-${made++}`;
/** (the page's ids start again with every page: they won't do for a file) */
const newIds = (): { id: string; fileId: string } => ({ id: newCellId(), fileId: randomId().slice(0, 8) });

/** What a notebook's file says of how a cell is shown, in Jupyter's words. */
export const isHidden = ({ metadata }: Cell, what: 'source' | 'outputs'): boolean =>
    (metadata.jupyter as MimeBundle | undefined)?.[`${what}_hidden`] === true || what === 'outputs' && metadata.collapsed === true;
const MAY_FAIL = 'raises-exception';
const tagsOf = ({ metadata: { tags } }: Cell): unknown[] => Array.isArray(tags) ? tags : [];
/** Jupyter's tag for a cell whose failure does not stop those that wait. */
export const mayFail = (cell: Cell): boolean => tagsOf(cell).includes(MAY_FAIL);
const FOLDED = 'jp-MarkdownHeadingCollapsed';
export const isFolded = (cell: Cell): boolean => cell.type === 'markdown' && cell.metadata[FOLDED] === true;

export interface Heading {
    level: number;
    text: string;
    cellId: string;
    /** Its place among the cell's headings. */
    index: number;
}

/** The headings of a text cell. */
export function headingsOf({ id, type, source }: Cell): Heading[] {
    if (type !== 'markdown') return [];
    let fence = '';
    const found: Heading[] = [];
    for (const line of source.split('\n')) {
        const mark = /^ {0,3}(`{3,}|~{3,})/.exec(line)?.[1];
        if (mark && (!fence || mark.startsWith(fence))) fence = fence ? '' : mark;
        const heading = fence || mark ? null : /^ {0,3}(#{1,6})[ \t]+(.*?)[ \t]*#*$/.exec(line);
        if (heading?.[2]) found.push({ level: heading[1]!.length, text: heading[2].replace(/[*`]|\[([^\]]*)\]\([^)]*\)/g, '$1'), cellId: id, index: found.length });
    }
    return found;
}

/** The level of the heading that a text cell starts with: its section can be folded. */
export const sectionLevel = (cell: Cell): number | undefined => {
    const first = /^(#{1,6})[ \t]+\S/.exec(cell.source.trimStart());
    return cell.type === 'markdown' && first ? first[1]!.length : undefined;
};

/** The cells that are in a folded section, by the cell that folds them. */
export function foldedCells(cells: readonly Cell[]): Map<string, string> {
    const inside = new Map<string, string>();
    let by: { id: string; level: number } | undefined;
    for (const cell of cells) {
        const level = sectionLevel(cell);
        if (by && level !== undefined && level <= by.level) by = undefined;
        if (by) inside.set(cell.id, by.id);
        else if (level !== undefined && isFolded(cell)) by = { id: cell.id, level };
    }
    return inside;
}

export class Notebook {
    /** The file but for its cells: what we don't know of it is written back as it was. */
    private file: Record<string, unknown> & { metadata: Record<string, Record<string, unknown> | undefined> };
    private cells: readonly Cell[];
    private readonly executions = new Map<string, Execution>();
    private readonly listeners = new Set<() => void>();
    private readonly past: Step[] = [];
    /** What was done last was to write in a cell, and not to arrange them. */
    written = false;
    private readonly future: Step[] = [];
    /** Counts what would be written differently. */
    private version = 0;
    private savedVersion = 0;

    /** From the file's JSON. Throws when it is not a notebook we can read. */
    constructor(json: unknown) {
        const file = json as (Notebook['file'] & { nbformat?: number; cells?: Record<string, unknown>[] }) | null;
        if (!Array.isArray(file?.cells)) {
            throw new Error((file?.nbformat ?? 4) < 4 ? 'This notebook is in an old format. Open and save it in Jupyter once to bring it up to date.' : 'This file is not a notebook.');
        }
        const { cells, ...rest } = file;
        this.file = { ...rest, metadata: rest.metadata ?? {} };
        this.cells = cells.map((cell) => ({
            id: newCellId(),
            ...(typeof cell.id === 'string' && { fileId: cell.id }),
            type: cell.cell_type === 'markdown' || cell.cell_type === 'raw' ? cell.cell_type : 'code',
            source: joined(cell.source),
            outputs: ((cell.outputs ?? []) as Record<string, unknown>[]).map(outputOf),
            count: (cell.execution_count as number | null | undefined) ?? null,
            state: 'idle',
            metadata: (cell.metadata ?? {}) as MimeBundle,
            attachments: cell.attachments as Record<string, MimeBundle> | undefined
        }));
    }

    /** What is written to the file. */
    toFile(): Record<string, unknown> {
        // Cells have ids since nbformat 4.5; an older notebook may have none
        const ids = Number(this.file.nbformat_minor ?? 0) >= 5;
        const cells = this.cells.map((cell) => ({
            cell_type: cell.type,
            ...(ids && { id: cell.fileId ?? cell.id }),
            metadata: cell.metadata,
            source: linesOf(cell.source),
            ...(cell.attachments && cell.type !== 'code' && { attachments: cell.attachments }),
            ...(cell.type === 'code' && { execution_count: cell.count, outputs: cell.outputs.map(outputToFile) })
        }));
        return { ...this.file, cells };
    }

    private get names(): { kernelspec?: { name?: string; language?: string }; language_info?: { name?: string } } {
        return this.file.metadata;
    }

    get kernelName(): string | undefined {
        return this.names.kernelspec?.name;
    }

    get language(): string | undefined {
        return this.names.kernelspec?.language ?? this.names.language_info?.name;
    }

    /** The reader has chosen this one: the file names it from now on. */
    setKernel(spec: { name: string; displayName: string; language: string }): void {
        const { language_info: info, ...metadata } = this.file.metadata;
        this.file = {
            ...this.file, metadata: {
                ...metadata,
                kernelspec: { name: spec.name, display_name: spec.displayName, language: spec.language },
                language_info: info && String(info.name).toLowerCase() === spec.language.toLowerCase() ? info : { name: spec.language }
            }
        };
        this.changed();
    }

    /** Whether there is something that the file does not have. */
    readonly unsaved = (): boolean => this.version !== this.savedVersion;

    /** To be called before writing; what it returns, once that is done: changes made meanwhile are still unsaved. */
    saving(): () => void {
        const { version } = this;
        return () => {
            this.savedVersion = version;
            this.tell();
        };
    }

    // For React's useSyncExternalStore: the list, and each cell in it, is a new object when it has changed, else the same.
    readonly current = (): readonly Cell[] => this.cells;
    readonly subscribe = (listener: () => void): (() => void) => {
        this.listeners.add(listener);
        return () => void this.listeners.delete(listener);
    };

    private tell(): void {
        for (const listener of this.listeners) listener();
    }

    private changed(cells = this.cells): void {
        this.cells = cells;
        this.version++;
        this.tell();
    }

    private change(id: string, changes: (cell: Cell) => Partial<Cell>): void {
        const at = this.cells.findIndex((cell) => cell.id === id);
        if (at < 0) return; // deleted meanwhile
        const made = changes(this.cells[at]!);
        if (Object.keys(made).some((key) => key !== 'state' && key !== 'question' && key !== 'took' && key !== 'skipped')) this.version++;
        this.cells = this.cells.with(at, { ...this.cells[at]!, ...made });
        this.tell();
    }

    // ---- the cells as they are arranged: each of these can be undone ----

    private arrange(cells: readonly Cell[]): void {
        this.past.push({ to: this.cells, from: cells });
        if (this.past.length > 100) this.past.shift();
        this.future.length = 0;
        this.written = false;
        this.changed(cells);
    }

    readonly canUndo = (): boolean => this.past.length > 0;
    readonly canRedo = (): boolean => this.future.length > 0;
    /** Returns the cell that it was about, when that is there. */
    undo(): string | undefined {
        return this.step(this.past, this.future);
    }

    redo(): string | undefined {
        return this.step(this.future, this.past);
    }

    private step(steps: Step[], back: Step[]): string | undefined {
        const step = steps.pop();
        if (!step) return undefined;
        const now = new Map(this.cells.map((cell) => [cell.id, cell]));
        const running = new Set([...this.executions.values()].map(({ cellId }) => cellId));
        const untouched = new Set(step.from);
        const before = new Map(step.from.map((cell) => [cell.id, cell.source]));
        const rewritten = (cell: Cell): boolean => before.get(cell.id) !== cell.source;
        // What was written in the other cells since, and what came out of them, stays
        const cells = step.to.map((cell): Cell => untouched.has(cell) ? now.get(cell.id) ?? cell
            : { ...cell, source: rewritten(cell) ? cell.source : now.get(cell.id)?.source ?? cell.source, state: running.has(cell.id) ? now.get(cell.id)?.state ?? cell.state : 'idle', question: now.get(cell.id)?.question });
        const about = cells.find((cell, i) => cell !== this.cells[i]) ?? cells.at(-1);
        back.push({ to: this.cells, from: cells });
        this.written = false;
        this.changed(cells);
        return about?.id;
    }

    private at(id: string): number {
        return this.cells.findIndex((cell) => cell.id === id);
    }

    /** A new cell before the one at `at`. Returns its id. */
    add(type: CellType, at: number): string {
        const ids = newIds();
        this.arrange(this.cells.toSpliced(at, 0, { ...ids, type, source: '', outputs: [], count: null, state: 'idle', metadata: {} }));
        return ids.id;
    }

    /** Copies of these, before the cell at `at`. Returns the first one's id. */
    paste(cells: readonly Cell[], at: number): string | undefined {
        const copies = cells.map((cell): Cell => ({ ...cell, ...newIds(), state: 'idle', question: undefined }));
        if (copies.length) this.arrange(this.cells.toSpliced(at, 0, ...copies));
        return copies[0]?.id;
    }

    remove(id: string): void {
        const at = this.at(id);
        if (at >= 0) this.arrange(this.cells.toSpliced(at, 1));
    }

    /** Up (-1) or down (1). */
    move(id: string, by: -1 | 1): void {
        const at = this.at(id);
        const other = this.cells[at + by];
        if (at < 0 || !other) return;
        this.arrange(this.cells.with(at + by, this.cells[at]!).with(at, other));
    }

    setType(id: string, type: CellType): void {
        const at = this.at(id);
        const cell = this.cells[at];
        if (cell && cell.type !== type) this.arrange(this.cells.with(at, { ...cell, type, outputs: [], count: null, took: undefined, skipped: undefined }));
    }

    /** In two, at a place in its text. The second is the cell that it was, with its output. */
    split(id: string, place: number): void {
        const at = this.at(id);
        const cell = this.cells[at];
        if (!cell) return;
        const first: Cell = {
            ...cell, ...newIds(), source: cell.source.slice(0, place).replace(/\n$/, ''), outputs: [], count: null, took: undefined, skipped: undefined, state: 'idle', question: undefined
        };
        this.arrange(this.cells.toSpliced(at, 1, first, { ...cell, source: cell.source.slice(place).replace(/^\n/, '') }));
    }

    /** With the cell below, as one of the kind that the upper is. */
    merge(id: string): void {
        const at = this.at(id);
        const [cell, next] = [this.cells[at], this.cells[at + 1]];
        if (!cell || !next) return;
        const source = [cell.source, next.source].filter(Boolean).join(cell.type === 'markdown' ? '\n\n' : '\n');
        const attachments = cell.attachments || next.attachments ? { ...next.attachments, ...cell.attachments } : undefined;
        this.arrange(this.cells.toSpliced(at, 2, { ...cell, source, ...(attachments && { attachments }), outputs: [], count: null, took: undefined, skipped: undefined }));
    }

    /** The texts of several cells at once, as one step. */
    rewrite(sources: ReadonlyMap<string, string>): void {
        if (sources.size) this.arrange(this.cells.map((cell) => sources.has(cell.id) ? { ...cell, source: sources.get(cell.id)! } : cell));
    }

    /** How cells are shown goes to the file, too. */
    hide(what: 'source' | 'outputs', hidden: boolean, ids: ReadonlySet<string>): void {
        this.changed(this.cells.map((cell) => {
            if (!ids.has(cell.id) || cell.type !== 'code' || isHidden(cell, what) === hidden) return cell;
            const { jupyter, collapsed, ...metadata } = cell.metadata;
            const { [`${what}_hidden`]: _, ...others } = (jupyter ?? {}) as MimeBundle;
            const said = { ...others, ...(hidden && { [`${what}_hidden`]: true }) };
            return {
                ...cell, metadata: { ...metadata, ...(what === 'source' && collapsed !== undefined && { collapsed }), ...(Object.keys(said).length > 0 && { jupyter: said }) }
            };
        }));
    }

    letFail(id: string, may: boolean): void {
        this.change(id, (cell) => {
            const { tags: _, ...metadata } = cell.metadata;
            const tags = [...tagsOf(cell).filter((tag) => tag !== MAY_FAIL), ...(may ? [MAY_FAIL] : [])];
            return { metadata: { ...metadata, ...(tags.length > 0 && { tags }) } };
        });
    }

    fold(id: string, folded: boolean): void {
        this.change(id, ({ metadata: { [FOLDED]: _, ...metadata } }) => ({ metadata: { ...metadata, ...(folded && { [FOLDED]: true }) } }));
    }

    /** Not of those that run: more is to come. */
    clearOutputs(): void {
        this.arrange(this.cells.map((cell) => cell.state === 'idle' && (cell.outputs.length || cell.count !== null || cell.skipped) ? { ...cell, outputs: [], count: null, took: undefined, skipped: undefined } : cell));
    }

    edit(id: string, source: string): void {
        this.written = true;
        this.change(id, () => ({ source }));
    }

    /** The requests that are not answered yet. */
    get pending(): string[] {
        return [...this.executions.keys()];
    }

    /** The cell's code was sent to the kernel, as the request `messageId`. */
    sent(id: string, messageId: string): void {
        for (const [key, one] of this.executions) if (one.cellId === id) this.executions.delete(key);
        this.executions.set(messageId, { cellId: id, replied: false, settled: false, clearNext: false });
        this.change(id, () => ({ outputs: [], count: null, state: 'waiting', question: undefined, took: undefined, skipped: undefined }));
    }

    /** Nothing more will come for these: they are done, or their kernel is gone. */
    forget(messageIds: Iterable<string> = this.pending): void {
        for (const id of messageIds) {
            const execution = this.executions.get(id);
            if (!execution) continue;
            this.executions.delete(id);
            this.change(execution.cellId, () => ({ state: 'idle', question: undefined }));
        }
    }

    /** The reader has typed this: it goes with the output, as in a terminal. Returns what was asked. */
    answered(id: string, value: string): Question | undefined {
        const question = this.cells.find((cell) => cell.id === id)?.question;
        const execution = [...this.executions.values()].find(({ cellId }) => cellId === id);
        if (!question || !execution) return undefined;
        this.change(id, () => ({ question: undefined }));
        this.output(execution, { type: 'stream', name: 'stdout', text: `${question.prompt}${question.password ? '········' : value}\n` });
        return question;
    }

    receive(message: KernelMessage): void {
        const { content } = message;
        const type = message.header.msg_type;
        // An output shown before can be changed by any code that runs later
        if (type === 'update_display_data') return this.updateDisplays(content);
        const parent = message.parent_header.msg_id ?? '';
        const execution = this.executions.get(parent);
        if (!execution) return;
        const { cellId } = execution;
        switch (type) {
            case 'execute_input':
                execution.began = Date.now();
                return this.change(cellId, () => ({ state: 'running', count: (content.execution_count as number | undefined) ?? null }));
            case 'stream':
                return this.output(execution, { type: 'stream', name: String(content.name), text: String(content.text) });
            case 'display_data':
            case 'execute_result': {
                const displayId = (content.transient as { display_id?: string } | undefined)?.display_id;
                return this.output(execution, { ...dataOf(content, type === 'execute_result'), ...(displayId && { displayId }) });
            }
            case 'input_request':
                return this.change(cellId, () => ({
                    question: { prompt: String(content.prompt ?? ''), password: content.password === true, header: message.header }
                }));
            case 'error':
                return this.output(execution, errorOf(content));
            case 'clear_output':
                if (content.wait) execution.clearNext = true;
                else this.change(cellId, () => ({ outputs: [] }));
                return;
            case 'status':
                if (content.execution_state === 'idle') execution.settled = true;
                break;
            case 'execute_reply':
                execution.replied = true;
                if (execution.began) this.change(cellId, () => ({ took: Date.now() - execution.began! }));
                // It never ran: not every kernel says it is idle after that, too
                if (content.status === 'aborted') {
                    execution.settled = true;
                    this.change(cellId, () => ({ skipped: true }));
                }
                if (typeof content.execution_count === 'number' && content.status !== 'aborted') {
                    this.change(cellId, () => ({ count: content.execution_count as number }));
                }
                break;
        }
        if (execution.replied && execution.settled) this.forget([parent]);
    }

    private output(execution: Execution, output: Output): void {
        const clear = execution.clearNext;
        execution.clearNext = false;
        this.change(execution.cellId, (cell) => {
            const before = clear ? [] : cell.outputs;
            const last = before.at(-1);
            if (output.type === 'stream' && last?.type === 'stream' && last.name === output.name) {
                return { outputs: [...before.slice(0, -1), shortened({ ...last, text: last.text + output.text })] };
            }
            return { outputs: [...before, output.type === 'stream' ? shortened(output) : output] };
        });
    }

    private updateDisplays(content: Record<string, unknown>): void {
        const displayId = (content.transient as { display_id?: string } | undefined)?.display_id;
        if (!displayId) return;
        const shows = (output: Output): boolean => output.type === 'data' && output.displayId === displayId;
        for (const cell of this.cells) {
            if (!cell.outputs.some(shows)) continue;
            this.change(cell.id, () => ({ outputs: cell.outputs.map((one) => shows(one) ? { ...dataOf(content, false), displayId, ...('count' in one && { count: one.count }) } : one) }));
        }
    }
}

/** An error as a kernel tells it, in one piece. */
export const tracebackText = ({ name, value, traceback }: Output & { type: 'error' }): string =>
    traceback.length > 0 ? traceback.map((line) => line.replace(/\n$/, '')).join('\n') : `${name}: ${value}`;

/** The kernel for a notebook: the one it names, else one for its language, else none (the reader chooses). */
export function kernelFor<T extends { name: string; language: string }>(notebook: { kernelName?: string; language?: string }, specs: readonly T[]): T | undefined {
    return specs.find(({ name }) => name === notebook.kernelName) ??
        specs.find(({ language }) => language.toLowerCase() === notebook.language?.toLowerCase());
}
