// The start page: new notebooks, what is running, and the files of a folder.
import { useCallback, useEffect, useRef, useState } from 'react';
import { addressOf, addressOfFolder, folderOf, isNotebook, joined, messageOf, moveRecent, nameOf, recentFiles, urlOf } from './paths.ts';
import {
    copyFile, endSession, type FileEntry, type KernelSpec, kernelSpecs, listFolder, listSessions, moveSessions, newFile, newFolder, newNotebook, removeFile, renameFile,
    type RunningSession, uploadFile
} from './server.ts';
import { Ago, ask, Icon, type IconName, Menu, Moon, sizeOf } from './ui.tsx';

const iconOf = ({ type, name }: FileEntry): IconName =>
    type === 'directory' ? 'folder' : type === 'notebook' ? 'notebook' : /\.(png|jpe?g|gif|svg|webp|bmp)$/i.test(name) ? 'image' : 'file';

const STATES: Record<string, string> = { idle: 'Ready', busy: 'Working', starting: 'Starting', restarting: 'Restarting', dead: 'Ended' };

type Column = 'name' | 'last_modified' | 'size';
function sorted(entries: FileEntry[], by: Column, down: boolean): FileEntry[] {
    const compare = (a: FileEntry, b: FileEntry): number => by === 'name' ? a.name.localeCompare(b.name, undefined, { numeric: true })
        : by === 'size' ? (a.size ?? 0) - (b.size ?? 0) : a.last_modified.localeCompare(b.last_modified);
    return entries.toSorted((a, b) => Number(b.type === 'directory') - Number(a.type === 'directory') || compare(a, b) * (down ? -1 : 1));
}

/** "R notebook", for a kernel named after its language; else the kernel's own name. */
const spokenOf = ({ displayName, language, name }: KernelSpec, specs: KernelSpec[]): string => {
    const known = { r: 'R', python: 'Python', stata: 'Stata' }[language.toLowerCase()];
    return known && !specs.some((other) => other.name !== name && other.language.toLowerCase() === language.toLowerCase()) ? `${known} notebook` : displayName;
};

export function Home({ folder, onError, alert }: { folder: string; onError: (error: unknown) => void; alert: React.ReactNode }): React.JSX.Element {
    const [entries, setEntries] = useState<FileEntry[]>();
    /** Undefined until the server has told. */
    const [known, setSpecs] = useState<KernelSpec[]>();
    const specs = known ?? [];
    const [sessions, setSessions] = useState<RunningSession[]>([]);
    const [recent, setRecent] = useState(recentFiles);
    const [filter, setFilter] = useState('');
    const [order, setOrder] = useState<{ by: Column; down: boolean }>({ by: 'name', down: false });
    const [uploading, setUploading] = useState('');
    const [dropping, setDropping] = useState(false);
    const chooser = useRef<HTMLInputElement>(null);
    const latest = useRef(folder);
    latest.current = folder;

    const load = useCallback(async (): Promise<void> => {
        setRecent(recentFiles());
        const wanted = latest.current;
        const [files, running] = await Promise.allSettled([listFolder(wanted), listSessions()]);
        if (latest.current !== wanted) return;
        if (files.status === 'fulfilled') setEntries(files.value);
        else onError(files.reason);
        if (running.status === 'fulfilled') setSessions(running.value);
    }, [onError]);
    useEffect(() => {
        setEntries(undefined);
        setFilter('');
        void load();
    }, [folder, load]);
    useEffect(() => {
        kernelSpecs().then(setSpecs, onError);
        // Looked at again when the reader comes back, and not all the time: a server that is asked never counts as idle
        const back = (): void => {
            if (document.visibilityState === 'visible') void load();
        };
        addEventListener('focus', back);
        document.addEventListener('visibilitychange', back);
        return () => {
            removeEventListener('focus', back);
            document.removeEventListener('visibilitychange', back);
        };
    }, [load, onError]);

    /** Does it, tells what went wrong, and looks at the folder again. */
    const act = async (work: () => Promise<unknown>): Promise<void> => {
        try {
            await work();
        } catch (error) {
            onError(error);
        }
        await load();
    };
    const create = (spec?: KernelSpec): Promise<void> => act(async () => void (location.hash = addressOf(await newNotebook(folder, spec))));
    const createText = (): Promise<void> => act(async () => {
        const name = await ask({ title: 'New file', field: { label: 'Name', value: 'untitled.txt' }, action: 'Create' });
        if (name) location.hash = addressOf(await newFile(joined(folder, name)));
    });
    const createFolder = (): Promise<void> => act(async () => {
        const name = await ask({ title: 'New folder', field: { label: 'Name', value: 'New folder' }, action: 'Create' });
        if (name) await newFolder(joined(folder, name));
    });
    const rename = (entry: FileEntry): Promise<void> => act(async () => {
        const path = await ask({
            title: 'Rename or move', text: 'To move it, put the folder before the name.', field: { label: 'New name', value: entry.path }, action: 'Rename'
        });
        const to = path?.replace(/^\/+|\/+$/g, '');
        if (!to || to === entry.path) return;
        await renameFile(entry.path, to);
        moveRecent(entry.path, to);
        await moveSessions(entry.path, to);
    });
    const remove = (entry: FileEntry): Promise<void> => act(async () => {
        const runs = sessions.filter((session) => session.path === entry.path);
        const sure = await ask({
            title: `Delete ${entry.name}?`, text: `${runs.length ? 'Its kernel is shut down, too. ' : ''}This can't be undone.`, action: 'Delete', danger: true
        });
        if (sure === undefined) return;
        await removeFile(entry.path);
        moveRecent(entry.path);
        for (const session of runs) await endSession(session.id);
    });
    const shutDown = (which: RunningSession[]): Promise<void> => act(async () => {
        const sure = await ask({
            title: which.length > 1 ? `Shut down all ${which.length} kernels?` : `Shut down the kernel of ${nameOf(which[0]!.path)}?`,
            text: `${which.length > 1 ? 'Their' : 'Its'} variables are lost. The files stay.`, action: 'Shut down', danger: true
        });
        if (sure !== undefined) for (const session of which) await endSession(session.id);
    });
    const upload = (files: File[]): Promise<void> => act(async () => {
        try {
            for (const file of files) {
                const there = (await listFolder(folder)).find(({ name }) => name.toLowerCase() === file.name.toLowerCase());
                if (there?.type === 'directory') throw new Error(`There is a folder named ${there.name} already.`);
                if (there && await ask({ title: `Replace ${there.name}?`, text: 'There is a file with this name already.', action: 'Replace', danger: true }) === undefined) continue;
                setUploading(`Uploading ${file.name}…`);
                await uploadFile(joined(folder, there?.name ?? file.name), file, (part) => setUploading(`Uploading ${file.name}: ${Math.round(part * 100)}%`));
            }
        } finally {
            setUploading('');
        }
    });

    const parts = folder ? folder.split('/') : [];
    const shown = sorted((entries ?? []).filter(({ name }) => name.toLowerCase().includes(filter.trim().toLowerCase())), order.by, order.down);
    const running = new Map(sessions.map((session) => [session.path, session]));
    const again = recent.filter((path) => !running.has(path)).slice(0, 5);
    const head = (by: Column, text: string): React.JSX.Element => (
        <th className={by} aria-sort={order.by === by ? order.down ? 'descending' : 'ascending' : undefined}>
            <button onClick={() => setOrder({ by, down: order.by === by ? !order.down : by !== 'name' })}>{text}</button>
        </th>
    );
    return (
        <main className={dropping ? 'home dropping' : 'home'}
            onDragOver={(event) => {
                if (!event.dataTransfer.types.includes('Files')) return;
                event.preventDefault();
                setDropping(true);
            }}
            onDragLeave={(event) => !event.currentTarget.contains(event.relatedTarget as Node | null) && setDropping(false)}
            onDrop={(event) => {
                event.preventDefault();
                setDropping(false);
                // (a folder comes as an entry of its own, and can't be read as a file)
                const files = [...event.dataTransfer.items].filter((item) => item.kind === 'file' && !item.webkitGetAsEntry()?.isDirectory).map((item) => item.getAsFile()!);
                if (files.length) void upload(files);
                else onError(new Error('Folders can\'t be uploaded. Make the folder here, and drop its files in it.'));
            }}>
            <section className="hero" aria-labelledby="new">
                <h1 id="new">Start a notebook</h1>
                <div className="cards">
                    {specs.map((spec) => (
                        <button key={spec.name} className="card" onClick={() => void create(spec)}>
                            <Moon language={spec.language} /><span>{spokenOf(spec, specs)}</span>
                        </button>
                    ))}
                    {known?.length === 0 && <button className="card" onClick={() => void create()}><Icon name="notebook" /><span>Notebook</span></button>}
                </div>
            </section>

            {alert}
            {(sessions.length > 0 || again.length > 0) && (
                <div className="now">
                    {sessions.length > 0 && (
                        <section aria-labelledby="running">
                            <h2 id="running">Still running{sessions.length > 1 && <button className="quiet" onClick={() => void shutDown(sessions)}>Shut down all</button>}</h2>
                            <ul className="rows runs">
                                {sessions.map((session) => (
                                    <li key={session.id}>
                                        <Moon language={specs.find(({ name }) => name === session.kernel.name)?.language ?? '?'} />
                                        {isNotebook(session.path) ? <a href={addressOf(session.path)} title={session.path}>{nameOf(session.path)}</a> : <span title={session.path}>{session.path}</span>}
                                        <span className={`note ${session.kernel.execution_state}`}>{STATES[session.kernel.execution_state] ?? session.kernel.execution_state}
                                            {session.kernel.execution_state !== 'busy' && <>, used <Ago time={session.kernel.last_activity} /></>}</span>
                                        <button onClick={() => void shutDown([session])} aria-label={`Shut down ${nameOf(session.path)}`}>Shut down</button>
                                    </li>
                                ))}
                            </ul>
                        </section>
                    )}
                    {again.length > 0 && (
                        <section aria-labelledby="recent">
                            <h2 id="recent">Recent</h2>
                            <ul className="rows">
                                {again.map((path) => (
                                    <li key={path}><Icon name={isNotebook(path) ? 'notebook' : 'file'} /><a href={addressOf(path)} title={path}>{nameOf(path)}</a><span className="note">{folderOf(path)}</span></li>
                                ))}
                            </ul>
                        </section>
                    )}
                </div>
            )}

            <section aria-labelledby="files">
                <h2 id="files">Files</h2>
                <div className="bar">
                    <nav className="crumbs" aria-label="Folder">
                        <a href="#/" aria-current={folder ? undefined : 'page'}>Home</a>
                        {parts.map((part, i) => <span key={i}> / <a href={addressOfFolder(parts.slice(0, i + 1).join('/'))} aria-current={i === parts.length - 1 ? 'page' : undefined}>{part}</a></span>)}
                    </nav>
                    <span className="space" />
                    <label className="note">Find <input type="search" value={filter} onChange={(event) => setFilter(event.target.value)} /></label>
                    <button onClick={() => void createText()}>New text file</button>
                    <button onClick={() => void createFolder()}>New folder</button>
                    <button className="main" onClick={() => chooser.current?.click()}>Upload files</button>
                    <button className="quiet round" onClick={() => void load()} title="Look again" aria-label="Look again"><Icon name="refresh" /></button>
                    <input ref={chooser} type="file" multiple hidden aria-label="Files to upload" onChange={(event) => {
                        const files = [...event.target.files ?? []];
                        event.target.value = '';
                        if (files.length) void upload(files);
                    }} />
                </div>
                {uploading && <p className="uploading" role="status">{uploading}</p>}
                <table className="list">
                    <thead><tr>{head('name', 'Name')}{head('last_modified', 'Changed')}{head('size', 'Size')}<th aria-label="What to do" /></tr></thead>
                    <tbody>
                        {shown.map((entry) => (
                            <tr key={entry.path}>
                                <td className="name">
                                    <a href={entry.type === 'directory' ? addressOfFolder(entry.path) : addressOf(entry.path)}><Icon name={iconOf(entry)} />{entry.name}</a>
                                    {running.has(entry.path) && <span className="tag">Running</span>}
                                </td>
                                <td className="last_modified"><Ago time={entry.last_modified} /></td>
                                <td className="size">{entry.type === 'directory' || entry.size == null ? '' : sizeOf(entry.size)}</td>
                                <td className="do">
                                    <Menu label={`More for ${entry.name}`} className="quiet" items={[
                                        { label: 'Rename or move', does: () => void rename(entry) },
                                        ...entry.type === 'directory' ? [] : [
                                            { label: 'Duplicate', does: () => void act(() => copyFile(entry.path)) },
                                            { label: 'Download', does: `${urlOf(entry.path)}?download=1`, download: true }
                                        ],
                                        { label: 'Delete', does: () => void remove(entry), danger: true }
                                    ]}><Icon name="more" /></Menu>
                                </td>
                            </tr>
                        ))}
                    </tbody>
                </table>
                {entries && !shown.length && <p className="nothing">{filter ? 'No file has this in its name.' : 'Nothing here yet. Start a notebook above, or drop files here.'}</p>}
                {shown.length > 0 && <p className="note drop">You can also drop files anywhere on this page.</p>}
            </section>
        </main>
    );
}
