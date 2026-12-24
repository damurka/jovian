// The server's side of the page, in the words every Jupyter Server knows -- Themisto (`--notebook`) is one, too.

/** The server's own address: the page is served one folder below it (…/notebook/). */
export const BASE = new URL('../', globalThis.location?.href ?? 'http://localhost/notebook/');

export interface FileEntry {
    name: string;
    path: string;
    type: 'directory' | 'file' | 'notebook';
    last_modified: string;
    size: number | null;
}

export interface KernelSpec {
    name: string;
    language: string;
    displayName: string;
}

/** An answer that is an error, with its HTTP status. */
export class ServerError extends Error {
    readonly status: number;
    constructor(status: number, message: string) {
        super(message);
        this.status = status;
    }
}

/** Each part of a path escaped, the slashes between them kept. */
export const escapePath = (path: string): string => path.split('/').map(encodeURIComponent).join('/');

async function request(method: string, path: string, body?: unknown): Promise<unknown> {
    const headers: Record<string, string> = {};
    if (body !== undefined) headers['Content-Type'] = 'application/json';
    // What a Jupyter Server wants to see from its own pages
    const xsrf = /(?:^|; )_xsrf=([^;]*)/.exec(document.cookie);
    if (xsrf) headers['X-XSRFToken'] = xsrf[1]!;
    // (Jupyter says nothing about keeping its answers: a browser would, and a file's time would be an old one)
    const response = await fetch(new URL(path, BASE), {
        method, headers, credentials: 'same-origin', cache: 'no-store', body: body === undefined ? undefined : JSON.stringify(body)
    });
    if (response.status === 204) return undefined;
    const text = await response.text();
    let answer: unknown;
    try {
        answer = JSON.parse(text);
    } catch {
        answer = undefined;
    }
    if (response.ok) return answer;
    if (response.status === 401) throw new ServerError(401, 'You are not logged in any more. Log in again in another tab, and go on here.');
    throw new ServerError(response.status, (answer as { message?: string } | undefined)?.message || `The server answered ${response.status}`);
}

export async function listFolder(path: string): Promise<FileEntry[]> {
    const model = await request('GET', `api/contents/${escapePath(path)}?type=directory`) as { content: FileEntry[] };
    return model.content.sort((a, b) => Number(b.type === 'directory') - Number(a.type === 'directory') || a.name.localeCompare(b.name));
}

interface NotebookFile {
    content: unknown;
    last_modified: string;
}

export const readNotebook = (path: string): Promise<NotebookFile> =>
    request('GET', `api/contents/${escapePath(path)}?type=notebook`) as Promise<NotebookFile>;

/** The file or folder, without what is in it. */
export const fileModel = (path: string): Promise<FileEntry> => request('GET', `api/contents/${escapePath(path)}?content=0`) as Promise<FileEntry>;

/** Undefined when it is not text. */
export async function readText(path: string): Promise<{ content: string; last_modified: string } | undefined> {
    try {
        return await request('GET', `api/contents/${escapePath(path)}?type=file&format=text`) as { content: string; last_modified: string };
    } catch (error) {
        if (error instanceof ServerError && error.status === 400) return undefined;
        throw error;
    }
}

/** When the file was last written, or undefined when there is none any more. */
async function fileTime(path: string): Promise<string | undefined> {
    try {
        return (await request('GET', `api/contents/${escapePath(path)}?content=0`) as NotebookFile).last_modified;
    } catch (error) {
        if (error instanceof ServerError && error.status === 404) return undefined;
        throw error;
    }
}

/** The file is not the one that was read: someone else has written it since. */
export class ChangedElsewhere extends Error {}

/**
 * Returns the file's new time. `since`: the time it had when it was read or written here last; if that has changed, nothing
 * is written. (The server can't be asked to do both in one: whoever writes in between, within milliseconds, is lost.)
 */
async function write(path: string, model: object, since?: string): Promise<string> {
    if (since !== undefined) {
        const now = await fileTime(path);
        if (now !== undefined && now !== since) throw new ChangedElsewhere();
    }
    return (await request('PUT', `api/contents/${escapePath(path)}`, model) as NotebookFile).last_modified;
}

export const writeNotebook = (path: string, content: unknown, since?: string): Promise<string> => write(path, { type: 'notebook', format: 'json', content }, since);
export const writeText = (path: string, content: string, since?: string): Promise<string> => write(path, { type: 'file', format: 'text', content }, since);

/** (Upper and lower case are the same to some systems: there, a file would be written over) */
async function exists(path: string): Promise<boolean> {
    const at = path.lastIndexOf('/');
    return (await listFolder(path.slice(0, Math.max(at, 0)))).some(({ name }) => name.toLowerCase() === path.slice(at + 1).toLowerCase());
}

/** An empty text file. Returns its path. */
export async function newFile(path: string): Promise<string> {
    if (await exists(path)) throw new Error(`${path} is there already.`);
    await writeText(path, '');
    return path;
}

export async function newFolder(path: string): Promise<void> {
    if (await exists(path)) throw new Error(`${path} is there already.`);
    await request('PUT', `api/contents/${escapePath(path)}`, { type: 'directory' });
}

/** What is sent at once. (A multiple of 3, so that every piece is whole in base64) */
const PIECE = 6_000_000;

const base64Of = (data: Blob): Promise<string> => new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve((reader.result as string).split(',')[1] ?? '');
    reader.onerror = () => reject(new Error('The file could not be read.'));
    reader.readAsDataURL(data);
});

/** `told`: how much of it is there, from 0 to 1. */
export async function uploadFile(path: string, file: File, told: (part: number) => void): Promise<void> {
    for (let at = 0, chunk = 1; at === 0 || at < file.size; at += PIECE, chunk++) {
        const last = at + PIECE >= file.size;
        const content = await base64Of(file.slice(at, at + PIECE));
        await request('PUT', `api/contents/${escapePath(path)}`, {
            type: 'file', format: 'base64', content, ...(!(last && chunk === 1) && { chunk: last ? -1 : chunk })
        });
        told(Math.min(1, (at + PIECE) / file.size));
    }
}

/** A new, empty notebook in a folder, for this kernel. Returns its path. */
export async function newNotebook(folder: string, spec?: KernelSpec): Promise<string> {
    const { path } = await request('POST', `api/contents/${escapePath(folder)}`, { type: 'notebook' }) as FileEntry;
    if (spec) {
        const metadata = { kernelspec: { name: spec.name, display_name: spec.displayName, language: spec.language }, language_info: { name: spec.language } };
        await writeNotebook(path, { cells: [], metadata, nbformat: 4, nbformat_minor: 5 });
    }
    return path;
}

/** A copy beside it. Returns the copy's path. */
export const copyFile = async (path: string): Promise<string> =>
    (await request('POST', `api/contents/${escapePath(path.includes('/') ? path.slice(0, path.lastIndexOf('/')) : '')}`, { copy_from: path }) as FileEntry).path;
export const removeFile = (path: string): Promise<unknown> => request('DELETE', `api/contents/${escapePath(path)}`);

/** Keeps the file as it is now, to go back to: one such version a file, as Jupyter does. */
export const keepVersion = (path: string): Promise<unknown> => request('POST', `api/contents/${escapePath(path)}/checkpoints`);

/** When it was kept, and what goes back to it. Undefined when there is none. */
export async function keptVersion(path: string): Promise<{ time: string; restore: () => Promise<unknown> } | undefined> {
    const all = await request('GET', `api/contents/${escapePath(path)}/checkpoints`) as { id: string; last_modified: string }[];
    const last = all.at(-1);
    return last && { time: last.last_modified, restore: () => request('POST', `api/contents/${escapePath(path)}/checkpoints/${encodeURIComponent(last.id)}`) };
}

export const renameFile = async (path: string, to: string): Promise<string> =>
    (await request('PATCH', `api/contents/${escapePath(path)}`, { path: to }) as FileEntry).path;

export async function kernelSpecs(): Promise<KernelSpec[]> {
    const answer = await request('GET', 'api/kernelspecs') as {
        kernelspecs: Record<string, { name: string; spec: { language: string; display_name: string } }>;
    };
    return Object.values(answer.kernelspecs)
        .map(({ name, spec }) => ({ name, language: spec.language, displayName: spec.display_name }))
        .sort((a, b) => a.displayName.localeCompare(b.displayName));
}

interface Session {
    id: string;
    path: string;
    kernel: { id: string; name: string; execution_state: string; last_activity: string } | null;
}
export type RunningSession = Session & { kernel: NonNullable<Session['kernel']> };

/** The files that have a kernel. */
export const listSessions = async (): Promise<RunningSession[]> =>
    (await request('GET', 'api/sessions') as Session[]).filter((one): one is RunningSession => one.kernel !== null).sort((a, b) => a.path.localeCompare(b.path));

/** The kernel goes, and its variables. */
export const endSession = (id: string): Promise<unknown> => request('DELETE', `api/sessions/${id}`);

/** A file, or a folder with files in it, is at `to` now: their kernels go with them. */
export async function moveSessions(from: string, to: string): Promise<void> {
    for (const { id, path } of await listSessions()) {
        if (path === from || path.startsWith(`${from}/`)) await moveSession(id, to + path.slice(from.length));
    }
}

/** The notebook's kernel, when one runs. */
export async function findSession(path: string): Promise<{ sessionId: string; kernelId: string; kernelName: string } | undefined> {
    const found = (await request('GET', 'api/sessions') as Session[]).find((one) => one.path === path);
    return found?.kernel ? { sessionId: found.id, kernelId: found.kernel.id, kernelName: found.kernel.name } : undefined;
}

/** The kernel of a notebook: the one it has already, or a new one. */
export async function openSession(path: string, kernelName: string): Promise<{ sessionId: string; kernelId: string; kernelName: string }> {
    const answer = await request('POST', 'api/sessions', { path, name: path.split('/').pop(), type: 'notebook', kernel: { name: kernelName } }) as {
        id: string;
        kernel: { id: string; name: string };
    };
    return { sessionId: answer.id, kernelId: answer.kernel.id, kernelName: answer.kernel.name };
}

/** The notebook has another name; its kernel goes on. */
export const moveSession = (sessionId: string, path: string): Promise<unknown> =>
    request('PATCH', `api/sessions/${sessionId}`, { path, name: path.split('/').pop(), type: 'notebook' });

/** The new kernel's id. */
export const changeKernel = async (sessionId: string, kernelName: string): Promise<string> =>
    (await request('PATCH', `api/sessions/${sessionId}`, { kernel: { name: kernelName } }) as { kernel: { id: string } }).kernel.id;
export const interruptKernel = (id: string): Promise<unknown> => request('POST', `api/kernels/${id}/interrupt`);
export const restartKernel = (id: string): Promise<unknown> => request('POST', `api/kernels/${id}/restart`);

// ---- what only Themisto tells: what is in the kernel ----

export interface Variable {
    name: string;
    type: string;
    size: string;
    summary: string;
    table: boolean;
}
export interface Variables {
    list: Variable[];
    /** Stata: the variables are columns of this one table. */
    dataset?: { rows: number; file: string };
}
export interface TablePage {
    rowCount: number;
    columns: { name: string; type: string }[];
    start: number;
    rowLabels: string[] | null;
    rows: (string | number | null)[][];
}

let themisto: Promise<boolean> | undefined;
const isThemisto = (): Promise<boolean> => themisto ??= request('GET', 'api/status').then((status) => (status as { themisto?: boolean }).themisto === true, () => {
    themisto = undefined;
    return false;
});

/** (it has its own word for an error, `error`) */
async function askKernel(id: string, what: string): Promise<unknown> {
    const response = await fetch(new URL(`sessions/${id}/${what}`, BASE), { credentials: 'same-origin', cache: 'no-store' });
    const answer = await response.json() as { error?: string };
    if (!response.ok) throw new ServerError(response.status, answer.error ?? `The server answered ${response.status}`);
    return answer;
}

export async function kernelVariables(id: string): Promise<Variables | undefined> {
    if (!await isThemisto()) return undefined;
    const answer = await askKernel(id, 'variables') as Variable[] | { observations: number; filename: string; variables: { name: string; type: string; label: string }[] };
    if (Array.isArray(answer)) return { list: answer };
    return {
        dataset: { rows: answer.observations, file: answer.filename },
        list: answer.variables.map(({ name, type, label }) => ({ name, type, size: '', summary: label, table: true }))
    };
}

/** A dataset of Stata's comes as Stata shows it (3.58), one of its variables as it is, to count with. */
export async function kernelTable(id: string, start: number, count: number, { name, column }: { name?: string; column?: string }): Promise<TablePage> {
    const wanted = new URLSearchParams({ start: String(start), count: String(count), ...(name !== undefined && { name }), ...(column !== undefined ? { variable: column } : name === undefined && { formatted: 'true' }) });
    const answer = await askKernel(id, `table?${wanted}`) as TablePage | { observations: number; variables: string[]; start: number; rows: TablePage['rows'] };
    return 'rowCount' in answer ? answer
        : { rowCount: answer.observations, columns: answer.variables.map((one) => ({ name: one, type: '' })), start: answer.start, rowLabels: null, rows: answer.rows };
}
