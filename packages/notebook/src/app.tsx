import { useCallback, useEffect, useState } from 'react';
import { FileView } from './file.tsx';
import { Home } from './home.tsx';
import { Kernel } from './kernel.ts';
import { kernelFor, Notebook } from './notebook.ts';
import { folderOf, isNotebook, messageOf, nameOf, pathInAddress, remember } from './paths.ts';
import { kernelSpecs, readNotebook } from './server.ts';
import { Brand, FileList } from './side.tsx';
import { Icon, Questions, ThemeMenu } from './ui.tsx';
import { NotebookView, type Open } from './view.tsx';

/** Whether the open file has changes that would be lost with it. */
let unsaved = (): boolean => false;
/** Saves it, when it is one that is saved by itself. Returns whether that is done. */
let saveFirst: (() => Promise<boolean>) | undefined;
const setUnsaved = (now: () => boolean, save?: () => Promise<boolean>): void => {
    unsaved = now;
    saveFirst = save;
};
addEventListener('beforeunload', (event) => {
    if (unsaved()) event.preventDefault();
});

/** The file or folder in the page's address. */
function useOpenPath(): string {
    const [path, setPath] = useState(pathInAddress);
    useEffect(() => {
        const listen = async (event: HashChangeEvent): Promise<void> => {
            if (unsaved() && !await saveFirst?.() && !confirm('This file has changes that are not saved. Leave it, and lose them?')) {
                history.replaceState(null, '', event.oldURL);
            } else {
                setPath(pathInAddress());
            }
        };
        const listener = (event: HashChangeEvent): void => void listen(event);
        addEventListener('hashchange', listener);
        return () => removeEventListener('hashchange', listener);
    }, []);
    return path;
}

export function App(): React.JSX.Element {
    const path = useOpenPath();
    const [opened, setOpened] = useState<Open>();
    const [round, setRound] = useState(0);
    const [error, setError] = useState('');
    const onError = useCallback((why: unknown) => setError(messageOf(why)), []);
    const reopen = useCallback(() => setRound((before) => before + 1), []);
    const folder = !path || path.endsWith('/') ? path.replace(/\/+$/, '') : undefined;
    const notebook = folder === undefined && isNotebook(path);
    useEffect(() => {
        setOpened(undefined);
        setError('');
        document.title = path ? `${nameOf(folder || path)} - Jovian` : 'Jovian';
        if (!notebook) return;
        let current = true;
        let kernel: Kernel | undefined;
        Promise.all([readNotebook(path), kernelSpecs()]).then(([file, specs]) => {
            if (!current) return;
            const read = new Notebook(file.content);
            kernel = new Kernel(path, read, kernelFor(read, specs)?.name, onError);
            setOpened({ path, time: file.last_modified, notebook: read, kernel, specs });
            remember(path);
        }).catch((why: unknown) => current && onError(why));
        return () => {
            current = false;
            kernel?.close();
        };
    }, [path, folder, notebook, round, onError]);
    const alert = error && <div className="alert" role="alert"><span>{error}</span><button onClick={() => setError('')} aria-label="Close"><Icon name="close" /></button></div>;
    if (folder !== undefined) {
        return (
            <div className="app start">
                <div className="top"><div><Brand folder="" /><ThemeMenu /></div></div>
                <Home folder={folder} onError={onError} alert={alert} />
                <Questions />
            </div>
        );
    }
    return (
        <div className="app">
            {!notebook && <div className="side"><Brand folder={folderOf(path)} /><FileList open={path} /></div>}
            <div className="work">
                {alert}
                {!notebook ? <FileView key={`${round} ${path}`} path={path} onError={onError} setUnsaved={setUnsaved} reopen={reopen} />
                    : opened ? <NotebookView key={`${round} ${opened.path}`} {...opened} onError={onError} setUnsaved={setUnsaved} reopen={reopen} />
                        : <p className="empty">{error ? '' : 'Opening…'}</p>}
            </div>
            <Questions />
        </div>
    );
}
