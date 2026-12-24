// What is at the left of an open file: the way back, the files beside it, and a notebook's headings.
import { useCallback, useEffect, useState } from 'react';
import type { Heading } from './notebook.ts';
import { addressOf, addressOfFolder, folderOf, messageOf, nameOf } from './paths.ts';
import { type FileEntry, listFolder, newNotebook } from './server.ts';
import { Icon } from './ui.tsx';

/** Leads to the start page. */
export const Brand = ({ folder }: { folder: string }): React.JSX.Element => (
    <a className="brand" href={addressOfFolder(folder)} title="All files, and what is running"><img src="./icon.svg" alt="" /><span>Jovian</span></a>
);

export function FileList({ open }: { open: string }): React.JSX.Element {
    const [folder, setFolder] = useState(folderOf(open));
    const [entries, setEntries] = useState<FileEntry[]>([]);
    const [error, setError] = useState('');
    const load = useCallback(() => {
        let current = true;
        listFolder(folder).then((list) => {
            if (!current) return;
            setEntries(list);
            setError('');
        }, (why) => current && setError(messageOf(why)));
        return () => void (current = false);
    }, [folder]);
    useEffect(load, [load, open]);
    const create = async (): Promise<void> => {
        try {
            const path = await newNotebook(folder);
            load();
            location.hash = addressOf(path);
        } catch (why) {
            setError(messageOf(why));
        }
    };
    return (
        <nav className="files" aria-label="Files">
            <div className="files-head">
                <span title={folder || 'The first folder'}>{folder ? nameOf(folder) : 'All files'}</span>
                <span>
                    <button onClick={() => void create()} title="New notebook" aria-label="New notebook"><Icon name="add" /></button>
                    <button onClick={load} title="Look again" aria-label="Look again"><Icon name="refresh" /></button>
                </span>
            </div>
            {error && <p className="note">{error}</p>}
            <ul>
                {folder && <li><button onClick={() => setFolder(folderOf(folder))}>..</button></li>}
                {entries.map(({ name, path, type }) => (
                    <li key={path}>
                        {type === 'directory' ? <button onClick={() => setFolder(path)}>{name}</button>
                            : <a className={type} href={addressOf(path)} aria-current={path === open ? 'page' : undefined}>{name}</a>}
                    </li>
                ))}
            </ul>
        </nav>
    );
}

function Outline({ headings, at, go }: { headings: Heading[]; at: Heading | undefined; go: (heading: Heading) => void }): React.JSX.Element {
    if (!headings.length) return <p className="note">The headings of your text cells are listed here. A heading starts with #, as in “# Results”.</p>;
    const least = Math.min(...headings.map(({ level }) => level));
    return (
        <nav className="outline" aria-label="Outline">
            {headings.map((heading) => (
                <button key={`${heading.cellId} ${heading.index}`} style={{ paddingLeft: 12 + 14 * (heading.level - least) }} className={heading.level === least ? 'first' : undefined}
                    aria-current={heading === at ? 'location' : undefined} onClick={() => go(heading)}>{heading.text}</button>
            ))}
        </nav>
    );
}

export type SideTab = 'outline' | 'files';
export function Side({ path, headings, at, go, tab, setTab, onClose }: {
    path: string; headings: Heading[]; at: Heading | undefined; go: (heading: Heading) => void; tab: SideTab; setTab: (tab: SideTab) => void; onClose: () => void;
}): React.JSX.Element {
    return (
        <div className="side">
            <div className="tabs">
                <button aria-pressed={tab === 'outline'} onClick={() => setTab('outline')}>Outline</button>
                <button aria-pressed={tab === 'files'} onClick={() => setTab('files')}>Files</button>
                <button className="close" onClick={onClose} title="Close" aria-label="Close this side"><Icon name="close" /></button>
            </div>
            {tab === 'outline' ? <Outline headings={headings} at={at} go={go} /> : <FileList open={path} />}
        </div>
    );
}
