// A file that is no notebook: text is edited, a picture shown, anything else downloaded.
import { useCallback, useEffect, useRef, useState } from 'react';
import { Editor } from './editor.tsx';
import { addressOfFolder, extensionOf, folderOf, nameOf, remember, urlOf } from './paths.ts';
import { ChangedElsewhere, type FileEntry, fileModel, readText, writeText } from './server.ts';
import { Icon, sizeOf } from './ui.tsx';

/** More than this makes a browser slow. */
const MOST = 5_000_000;
const PICTURE = /^(png|jpe?g|gif|svg|webp|bmp|ico)$/;

interface Text {
    text: string;
    time: string;
    /** How the file ends its lines: the editor knows only \n. */
    ending: string;
}

export function FileView({ path, onError, setUnsaved, reopen }: {
    path: string; onError: (error: unknown) => void; setUnsaved: (unsaved: () => boolean) => void; reopen: () => void;
}): React.JSX.Element {
    const [model, setModel] = useState<FileEntry>();
    const [opened, setOpened] = useState<Text>();
    const [dirty, setDirty] = useState(false);
    const [saving, setSaving] = useState(false);
    const [conflict, setConflict] = useState(false);
    const text = useRef('');
    const saved = useRef('');
    const time = useRef('');
    const writing = useRef(false);

    useEffect(() => {
        let current = true;
        (async () => {
            const found = await fileModel(path);
            if (!current) return;
            setModel(found);
            remember(path);
            if (PICTURE.test(extensionOf(path)) || (found.size ?? 0) > MOST) return;
            const read = await readText(path);
            if (!current || !read) return;
            text.current = saved.current = read.content.replace(/\r\n?/g, '\n');
            time.current = read.last_modified;
            setOpened({ text: text.current, time: read.last_modified, ending: /\r\n?|\n/.exec(read.content)?.[0] ?? '\n' });
        })().catch((error: unknown) => current && onError(error));
        return () => void (current = false);
    }, [path, onError]);

    const save = useCallback(async (over = false): Promise<void> => {
        if (!opened || writing.current) return;
        writing.current = true;
        setSaving(true);
        try {
            const now = text.current;
            time.current = await writeText(path, now.replaceAll('\n', opened.ending), over ? undefined : time.current);
            saved.current = now;
            setDirty(text.current !== now);
            setConflict(false);
        } catch (error) {
            if (error instanceof ChangedElsewhere) setConflict(true);
            else onError(new Error(`Not saved. ${error instanceof Error ? error.message : String(error)}`));
        } finally {
            writing.current = false;
            setSaving(false);
        }
    }, [opened, path, onError]);

    useEffect(() => {
        setUnsaved(() => text.current !== saved.current);
        const listen = (event: KeyboardEvent): void => {
            if (!(event.ctrlKey || event.metaKey) || event.altKey || event.shiftKey || event.key.toLowerCase() !== 's') return;
            event.preventDefault();
            void save();
        };
        addEventListener('keydown', listen);
        return () => {
            setUnsaved(() => false);
            removeEventListener('keydown', listen);
        };
    }, [save, setUnsaved]);

    const picture = PICTURE.test(extensionOf(path));
    return (
        <main>
            <header>
                <h1 title={path}>{nameOf(path)}</h1>
                {opened && <>
                    <span className="note" role="status">{saving ? 'Saving…' : dirty ? 'Not saved' : 'Saved'}</span>
                    <button onClick={() => void save()} disabled={!dirty || saving} title="Save (Ctrl+S)">Save</button>
                </>}
                <span className="space" />
                <a className="button" href={urlOf(path)} target="_blank" rel="noopener">Open in a new tab</a>
                <a className="button" href={`${urlOf(path)}?download=1`} download="">Download</a>
                <a className="button" href={addressOfFolder(folderOf(path))} title="Close" aria-label="Close"><Icon name="close" /></a>
            </header>
            {conflict && (
                <div className="alert" role="alert">
                    <span>Not saved: this file was changed elsewhere since you opened it.</span>
                    <span>
                        <button onClick={() => void save(true)}>Replace it with mine</button>{' '}
                        <button onClick={() => confirm('Open the other version? Your changes are lost.') && reopen()}>Open the other version</button>{' '}
                        <button onClick={() => setConflict(false)} aria-label="Close">×</button>
                    </span>
                </div>
            )}
            {opened ? (
                <div className="text-file">
                    <Editor whole text={opened.text} language={extensionOf(path)} label={nameOf(path)} focused onChange={(now) => {
                        text.current = now;
                        setDirty(now !== saved.current);
                    }} />
                </div>
            ) : model && picture ? (
                <div className="picture"><img src={`${urlOf(path)}?t=${encodeURIComponent(model.last_modified)}`} alt={nameOf(path)} /></div>
            ) : model && <p className="empty">{model.size != null && model.size > MOST ? `This file is too large to show here (${sizeOf(model.size)}).` : 'This file is not text, so it can\'t be shown here.'} Download it to open it.</p>}
        </main>
    );
}
