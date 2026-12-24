// An open notebook: its menus and tools, its cells, and what is at their sides.
import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import { type CellActions, CellView, focusCell } from './cell.tsx';
import { type Mark, selectionIn, undoIn } from './editor.tsx';
import { download, pageOf, scriptEnding, scriptOf } from './export.ts';
import { findAll, type Match, replaced } from './find.ts';
import type { Kernel } from './kernel.ts';
import { type Cell, type CellType, foldedCells, headingsOf, isFolded, isHidden, mayFail, type MimeBundle, type Notebook, sectionLevel } from './notebook.ts';
import { Panel, type PanelTab } from './panel.tsx';
import { addressOf, addressOfFolder, folderOf, joined, messageOf, moveRecent, nameOf, urlOf } from './paths.ts';
import { ChangedElsewhere, copyFile, keepVersion, type KernelSpec, keptVersion, newNotebook, renameFile, writeNotebook } from './server.ts';
import { Brand, Side, type SideTab } from './side.tsx';
import { ask, Dialog, Icon, Menu, MenuBar, type MenuItem, Moon, type NamedMenu, ThemeMenu, useKept, useThemes } from './ui.tsx';

const STATUS = {
    none: 'Not started: runs with the first cell', starting: 'Starting', idle: 'Ready', busy: 'Working',
    restarting: 'Restarting', lost: 'Connection lost, trying again', ended: 'Ended: restart it to go on'
};
const SHORT = { ...STATUS, none: 'Not started', lost: 'Connection lost', ended: 'Ended' };

const KEYS: [string, [string, string][]][] = [
    ['Anywhere', [['Ctrl+S', 'Save'], ['Shift+Enter', 'Run, and go to the next cell'], ['Ctrl+Enter', 'Run'], ['Alt+Enter', 'Run, and make a cell below'], ['Ctrl+F', 'Find and replace'], ['Ctrl+Shift+C', 'All commands']]],
    ['While you write', [['Tab', 'Complete, or indent'], ['Shift+Tab', 'Help on what is at the cursor'], ['Ctrl+Shift+-', 'Split the cell at the cursor'], ['Escape', 'Leave the text: the keys below work']]],
    ['When a cell is chosen', [
        ['Enter', 'Write in it'], ['↑ ↓  or  K J', 'Choose the cell above or below'], ['A  B', 'New cell above, below'], ['X  C  V', 'Cut, copy, paste below'], ['D D', 'Delete it'],
        ['Z', 'Undo the last change to the cells'], ['Y  M', 'Make it code, text'], ['Shift+M', 'Merge it with the next'], ['L', 'Line numbers'], ['I I', 'Stop the kernel'],
        ['0 0', 'Restart the kernel'], ['H', 'This list']
    ]]
];

const Shortcuts = ({ onClose }: { onClose: () => void }): React.JSX.Element => (
    <Dialog label="Keys" onClose={onClose}>
        {KEYS.map(([when, keys]) => (
            <section key={when}>
                <h2>{when}</h2>
                <dl>{keys.map(([key, does]) => <div key={key}><dt><kbd>{key}</kbd></dt><dd>{does}</dd></div>)}</dl>
            </section>
        ))}
        <form method="dialog"><button autoFocus>Close</button></form>
    </Dialog>
);

/** Everything in the menus, found by its name. */
function Commands({ menus, onClose }: { menus: NamedMenu[]; onClose: () => void }): React.JSX.Element {
    const [wanted, setWanted] = useState('');
    const words = wanted.toLowerCase().split(/\s+/);
    const all = menus.flatMap(({ name, items }) => items.map((item) => ({ ...item, menu: name })))
        .filter(({ label, menu, disabled }) => !disabled && words.every((word) => `${menu} ${label}`.toLowerCase().includes(word)));
    const does = (item: MenuItem): void => {
        onClose();
        if (typeof item.does === 'string') open(item.does, '_blank', 'noopener');
        // (the dialog gives the focus back to where it was before: that first)
        else setTimeout(item.does);
    };
    return (
        <Dialog label="All commands" className="commands" onClose={onClose}>
            <form onSubmit={(event) => {
                event.preventDefault();
                if (all[0]) does(all[0]);
            }}><input type="search" autoFocus placeholder="What do you want to do?" aria-label="Find a command" value={wanted} onChange={(event) => setWanted(event.target.value)} /></form>
            <ul>
                {all.map((item) => <li key={`${item.menu} ${item.label}`}><button onClick={() => does(item)}><span>{item.label}</span><kbd>{item.keys}</kbd><small>{item.menu}</small></button></li>)}
                {!all.length && <li className="note">Nothing has this name.</li>}
            </ul>
        </Dialog>
    );
}

function FindBar({ wanted, setWanted, matches, at, go, replace, onClose }: {
    wanted: string; setWanted: (text: string) => void; matches: Match[]; at: number; go: (by: number) => void; replace: (by: string, all: boolean) => void; onClose: () => void;
}): React.JSX.Element {
    const [other, setOther] = useState('');
    return (
        <form className="find" role="search" aria-label="Find and replace" onSubmit={(event) => {
            event.preventDefault();
            go(1);
        }} onKeyDown={(event) => event.key === 'Escape' && onClose()}>
            <label>Find <input id="find" autoFocus value={wanted} autoComplete="off" spellCheck={false} onChange={(event) => setWanted(event.target.value)} /></label>
            <span className="note" role="status">{!wanted ? '' : matches.length ? `${at + 1} of ${matches.length}` : 'Not found'}</span>
            <button type="button" disabled={!matches.length} onClick={() => go(-1)}>Previous</button>
            <button disabled={!matches.length}>Next</button>
            <label>Replace with <input value={other} autoComplete="off" spellCheck={false} onChange={(event) => setOther(event.target.value)} /></label>
            <button type="button" disabled={!matches.length} onClick={() => replace(other, false)}>Replace</button>
            <button type="button" disabled={!matches.length} onClick={() => replace(other, true)}>Replace all</button>
            <span className="space" />
            <button type="button" className="quiet" onClick={onClose}>Close</button>
        </form>
    );
}

/** Cells that were cut or copied: for any notebook opened in this tab. */
let clipboard: readonly Cell[] = [];

const GUIDE = 'https://github.com/damurka/jovian/blob/main/docs/guides/notebook.md';
const MANUALS: Record<string, string> = { r: 'https://cran.r-project.org/manuals.html', python: 'https://docs.python.org/3/', stata: 'https://www.stata.com/features/documentation/' };
const LANGUAGES: Record<string, string> = { r: 'R', python: 'Python', stata: 'Stata' };

export interface Open {
    path: string;
    /** When the file was written that this is. */
    time: string;
    notebook: Notebook;
    kernel: Kernel;
    specs: KernelSpec[];
}

export function NotebookView({ path, time, notebook, kernel, specs, onError, setUnsaved, reopen }: Open & {
    onError: (error: unknown) => void; setUnsaved: (unsaved: () => boolean, save?: () => Promise<boolean>) => void; reopen: () => void;
}): React.JSX.Element {
    const cells = useSyncExternalStore(notebook.subscribe, notebook.current);
    const dirty = useSyncExternalStore(notebook.subscribe, notebook.unsaved);
    const kernelState = useSyncExternalStore(kernel.subscribe, kernel.current);
    const { name, status } = kernelState;
    const [saving, setSaving] = useState(false);
    const [conflict, setConflict] = useState(false);
    const [chosenId, setChosen] = useState<string>();
    const [dialog, setDialog] = useState<'keys' | 'commands'>();
    const [finding, setFinding] = useState(false);
    const [wanted, setWanted] = useState('');
    const [matchAt, setMatchAt] = useState(0);
    const [help, setHelp] = useState<MimeBundle | string>();
    // On a small screen they lie over the notebook: they start closed there, and that is kept apart
    const small = useMemo(() => innerWidth < 1000, []);
    const [side, setSide] = useKept(small ? 'side-small' : 'side', !small);
    const [panel, setPanel] = useKept(small ? 'panel-small' : 'panel', innerWidth >= 1200);
    const [sideTab, setSideTab] = useState<SideTab>('outline');
    const [panelTab, setPanelTab] = useState<PanelTab>('variables');
    const [numbers, setNumbers] = useKept('line-numbers', false);
    const [autosave, setAutosave] = useKept('autosave', true);
    const themes = useThemes();
    const lastKey = useRef({ key: '', time: 0 });
    const fileTime = useRef(time);
    const kept = useRef(false);
    const failed = useRef(false);
    const writing = useRef<Promise<boolean>>(undefined);
    const language = specs.find((spec) => spec.name === name)?.language ?? notebook.language;

    /** `over`: whatever is there. Returns whether it is saved. */
    const save = useCallback((over = false): Promise<boolean> => writing.current ??= (async () => {
        setSaving(true);
        try {
            const done = notebook.saving();
            // As it was before this page wrote to it, to go back to. (Saving matters more, if that can't be)
            kept.current ||= await keepVersion(path).then(() => true, () => false);
            fileTime.current = await writeNotebook(path, notebook.toFile(), over ? undefined : fileTime.current);
            done();
            failed.current = false;
            setConflict(false);
            return true;
        } catch (error) {
            failed.current = true;
            if (error instanceof ChangedElsewhere) setConflict(true);
            else onError(new Error(`Not saved. ${messageOf(error)}`));
            return false;
        } finally {
            writing.current = undefined;
            setSaving(false);
        }
    })(), [notebook, path, onError]);

    useEffect(() => {
        setUnsaved(notebook.unsaved, autosave ? save : undefined);
        return () => setUnsaved(() => false);
    }, [notebook, setUnsaved, autosave, save]);
    useEffect(() => {
        if (!autosave || !dirty || saving || conflict) return;
        const timer = setTimeout(() => void save(), failed.current ? 60_000 : 10_000);
        return () => clearTimeout(timer);
    }, [autosave, dirty, saving, conflict, save]);

    const showHelp = useCallback((found: MimeBundle | string) => {
        setHelp(found);
        setPanelTab('help');
        setPanel(true);
    }, [setPanel]);
    useEffect(() => {
        kernel.onHelp = showHelp;
    }, [kernel, showHelp]);

    /** To a cell, out of the folded section that it may be in. */
    const go = useCallback((id: string | undefined, edit = true): void => {
        if (!id) return;
        for (let by; (by = foldedCells(notebook.current()).get(id)) !== undefined;) notebook.fold(by, false);
        focusCell(id, edit);
    }, [notebook]);

    const restart = useCallback(async (): Promise<boolean> => {
        if (await ask({ title: 'Restart the kernel?', text: 'Its variables are lost.', action: 'Restart' }) === undefined) return false;
        await kernel.restart();
        return true;
    }, [kernel]);

    const { actions, copy, cut, paste } = useMemo(() => {
        const at = (id: string): number => notebook.current().findIndex((cell) => cell.id === id);
        const step: CellActions['step'] = (id, by, edit) => {
            const all = notebook.current();
            const folded = foldedCells(all);
            let next = at(id) + by;
            while (all[next] && folded.has(all[next]!.id)) next += by;
            if (all[next]) focusCell(all[next]!.id, edit);
        };
        /** The place after the cell, and after what is folded into it. */
        const below = (id: string): number => {
            const all = notebook.current();
            const folded = foldedCells(all);
            let next = at(id) + 1;
            while (all[next] && folded.has(all[next]!.id)) next++;
            return next;
        };
        const run: CellActions['run'] = (id, then) => {
            const all = notebook.current();
            const { type } = all[at(id)]!;
            if (type === 'code') void kernel.run([id]);
            else if (then === 'stay') focusCell(id, false);
            if (then === 'next') focusCell(all[below(id)]?.id ?? notebook.add('code', all.length));
            if (then === 'new') focusCell(notebook.add('code', below(id)));
        };
        const remove = (id: string, edit: boolean): void => {
            const place = at(id);
            notebook.remove(id);
            const left = notebook.current();
            const near = left[place] ?? left[place - 1];
            if (near) focusCell(near.id, edit);
        };
        const split = (id: string): void => {
            const place = selectionIn(document.getElementById(id));
            if (!place) return;
            notebook.split(id, place.at);
            focusCell(id);
        };
        const merge = (id: string, edit: boolean): void => {
            // (what is folded away is not to vanish into another cell)
            if (foldedCells(notebook.current()).get(notebook.current()[at(id) + 1]?.id ?? '')) notebook.fold(id, false);
            notebook.merge(id);
            focusCell(id, edit);
        };
        const copy = (id: string): void => void (clipboard = notebook.current().filter((cell) => cell.id === id));
        const cut = (id: string): void => {
            copy(id);
            remove(id, false);
        };
        const paste = (id: string | undefined): void => {
            const first = notebook.paste(clipboard, id === undefined ? 0 : below(id));
            if (first) focusCell(first, false);
        };
        /** Returns whether it was one of ours. */
        const command = (id: string, key: string, twice: boolean): boolean => {
            switch (key) {
                case 'ArrowUp': case 'k': step(id, -1, false); break;
                case 'ArrowDown': case 'j': step(id, 1, false); break;
                case 'a': focusCell(notebook.add('code', at(id)), false); break;
                case 'b': focusCell(notebook.add('code', below(id)), false); break;
                case 'x': cut(id); break;
                case 'c': copy(id); break;
                case 'v': paste(id); break;
                case 'd': if (twice) remove(id, false); break;
                case 'z': go(notebook.undo(), false); break;
                case 'y': notebook.setType(id, 'code'); break;
                case 'm': notebook.setType(id, 'markdown'); break;
                case 'l': toggles.current.numbers(); break;
                case 'i': if (twice) void kernel.interrupt(); break;
                case '0': if (twice) void restart(); break;
                case 'h': setDialog('keys'); break;
                case 'Escape': toggles.current.closeHelp(); break;
                default: return false;
            }
            return true;
        };
        const actions: CellActions = {
            edit: (id, text) => notebook.edit(id, text),
            run, step, split, onError,
            merge: (id) => merge(id, true),
            answer: (id, value) => {
                kernel.answer(id, value);
                focusCell(id);
            },
            complete: (code, place) => kernel.complete(code, place),
            help: (code, place) => void kernel.help(code, place).then(showHelp),
            key: (id, event) => {
                if (event.key === 'Enter') {
                    event.preventDefault();
                    return run(id, event.shiftKey ? 'next' : event.altKey ? 'new' : 'stay');
                }
                if (event.ctrlKey || event.metaKey || event.altKey || event.repeat && event.key.length === 1) return;
                if (event.shiftKey && event.key === 'M') {
                    event.preventDefault();
                    return merge(id, false);
                }
                const { key, time } = lastKey.current;
                const twice = key === event.key && event.timeStamp - time < 800;
                lastKey.current = twice ? { key: '', time: 0 } : { key: event.key, time: event.timeStamp };
                if (command(id, event.key.length === 1 ? event.key.toLowerCase() : event.key, twice)) event.preventDefault();
            },
            addBelow: (id) => focusCell(notebook.add('code', below(id))),
            remove: (id) => remove(id, false),
            move: (id, by) => {
                notebook.move(id, by);
                focusCell(id, false);
            },
            setType: (id, type) => notebook.setType(id, type),
            hide: (id, what, hidden) => notebook.hide(what, hidden, new Set([id])),
            fold: (id, folded) => notebook.fold(id, folded),
            image: (cell, source) => {
                const attached = source.startsWith('attachment:') && Object.entries(cell.attachments?.[decodeURIComponent(source.slice(11))] ?? {})[0];
                if (attached) return `data:${attached[0]};base64,${String(attached[1])}`;
                if (/^[a-z][a-z\d+.-]*:|^\/\//i.test(source)) return source;
                // (as a browser reads it: "../figures/a.png" beside the notebook)
                return new URL(source, urlOf(path)).href;
            }
        };
        return { actions, copy, cut, paste };
    }, [notebook, kernel, path, restart, go, showHelp, onError]);

    const toggles = useRef({ numbers: () => undefined as void, closeHelp: () => undefined as void });
    toggles.current = {
        numbers: () => setNumbers(!numbers),
        closeHelp: () => {
            setHelp(undefined);
            setPanelTab('variables');
            if (small) setPanel(false);
        }
    };

    // ---- what the menus do ----

    const chosen = cells.find(({ id }) => id === chosenId) ?? cells[0];
    const place = chosen ? cells.indexOf(chosen) : -1;
    const element = (): HTMLElement | null => chosen ? document.getElementById(chosen.id) : null;
    const code = cells.filter(({ type }) => type === 'code');
    const working = cells.some((cell) => cell.state !== 'idle');
    const started = status !== 'none' && status !== 'starting';

    const act = async (work: () => Promise<unknown>): Promise<void> => {
        try {
            await work();
        } catch (error) {
            onError(error);
        }
    };
    const rename = (): Promise<void> => act(async () => {
        const given = await ask({ title: 'Rename', field: { label: 'New name', value: nameOf(path) }, action: 'Rename' });
        if (!given || given === nameOf(path)) return;
        if (/[\\/]/.test(given)) throw new Error('A name has no slashes in it.');
        if (notebook.unsaved() && !await save()) return;
        const to = await renameFile(path, joined(folderOf(path), given.endsWith('.ipynb') ? given : `${given}.ipynb`));
        moveRecent(path, to);
        await kernel.moved(to);
        location.hash = addressOf(to);
    });
    const runAll = (): void => void kernel.run(cells.map((cell) => cell.id));
    const restartAndRun = async (): Promise<void> => {
        if (status !== 'none') {
            if (await ask({ title: 'Restart and run all?', text: 'The kernel\'s variables are lost.', action: 'Restart and run' }) === undefined) return;
            await kernel.restart();
        }
        await kernel.run(notebook.current().map((cell) => cell.id));
    };
    const shutDown = async (): Promise<boolean> => {
        if (await ask({ title: 'Shut down the kernel?', text: 'Its variables are lost. The notebook stays.', action: 'Shut down', danger: true }) === undefined) return false;
        await kernel.shutDown();
        return true;
    };
    const closeFile = (): void => void (location.hash = addressOfFolder(folderOf(path)));
    const closeAndShutDown = (): Promise<void> => act(async () => {
        if (notebook.unsaved() && !await save()) return;
        if (!started || await shutDown()) closeFile();
    });
    const duplicate = (): Promise<void> => act(async () => {
        if (notebook.unsaved() && !await save()) return;
        location.hash = addressOf(await copyFile(path));
    });
    const goBack = (): Promise<void> => act(async () => {
        const version = await keptVersion(path);
        if (!version) throw new Error('There is no earlier version: one is kept when you save changes.');
        const sure = await ask({
            title: 'Go back to the earlier version?', text: `It is from ${new Date(version.time).toLocaleString()}, before the changes that were saved since. Those are lost.`,
            action: 'Go back', danger: true
        });
        if (sure === undefined) return;
        await version.restore();
        reopen();
    });
    const choose = async (spec: KernelSpec): Promise<void> => {
        if (spec.name === name) return;
        if (status !== 'none' && await ask({ title: `Change the kernel to ${spec.displayName}?`, text: 'The one that runs is ended, and its variables are lost.', action: 'Change' }) === undefined) return;
        notebook.setKernel(spec);
        await kernel.choose(spec.name);
    };
    const undo = (again = false): void => {
        // What was done last: writing in this cell, or something with the cells
        if (notebook.written && undoIn(element(), again)) return;
        const about = again ? notebook.redo() : notebook.undo();
        if (about) go(about, false);
        else undoIn(element(), again);
    };
    const add = (type: CellType): void => focusCell(notebook.add(type, place + 1));
    const allHidden = (what: 'source' | 'outputs'): boolean => code.length > 0 && code.every((cell) => isHidden(cell, what));
    const hideAll = (what: 'source' | 'outputs'): void => notebook.hide(what, !allHidden(what), new Set(code.map(({ id }) => id)));
    const section = cells.slice(0, place + 1).findLast((cell) => sectionLevel(cell) !== undefined);
    const bare = nameOf(path).replace(/\.ipynb$/, '');
    const ending = scriptEnding(language);
    const key = language?.toLowerCase() ?? '';
    const spoken = LANGUAGES[key] ?? language ?? 'No kernel';

    // ---- find ----

    const matches = useMemo(() => finding ? findAll(cells, wanted) : [], [cells, wanted, finding]);
    const current = matches.length ? Math.min(matchAt, matches.length - 1) : 0;
    const marks = useMemo(() => {
        const by = new Map<string, Mark[]>();
        matches.forEach(({ cellId, from, to }, i) => by.set(cellId, [...by.get(cellId) ?? [], { from, to, current: i === current }]));
        return by;
    }, [matches, current]);
    const found = matches[current]?.cellId;
    useEffect(() => {
        if (!found) return;
        for (let by; (by = foldedCells(notebook.current()).get(found)) !== undefined;) notebook.fold(by, false);
        notebook.hide('source', false, new Set([found]));
        document.getElementById(found)?.scrollIntoView({ block: 'nearest' });
    }, [found, current, notebook]);
    const find = (): void => {
        setFinding(true);
        document.querySelector<HTMLInputElement>('#find')?.select();
    };

    const menus: NamedMenu[] = [
        { name: 'File', items: [
            { label: 'New notebook', does: () => void act(async () => void (location.hash = addressOf(await newNotebook(folderOf(path), specs.find((spec) => spec.name === name))))) },
            { label: 'Open', does: closeFile },
            { label: 'Make a copy', does: () => void duplicate() },
            { label: 'Rename', does: () => void rename(), disabled: working },
            { label: 'Save', does: () => void save(), keys: 'Ctrl S', disabled: !dirty || saving },
            { label: 'Save by itself', does: () => setAutosave(!autosave), checked: autosave },
            { label: 'Go back to the earlier version', does: () => void goBack() },
            { label: 'Download notebook (.ipynb)', does: () => download(nameOf(path), JSON.stringify(notebook.toFile(), null, 1), 'application/x-ipynb+json'), gap: true },
            ...ending ? [{ label: `Export as a script (.${ending})`, does: () => download(`${bare}.${ending}`, scriptOf(cells, language), 'text/plain') }] : [],
            { label: 'Export as a web page (.html)', does: () => void act(async () => download(`${bare}.html`, await pageOf(bare, cells, language, actions.image), 'text/html')) },
            { label: 'Print, or save as PDF', does: () => setTimeout(print), keys: 'Ctrl P' },
            { label: 'Close and shut down', does: () => void closeAndShutDown(), gap: true }
        ] },
        { name: 'Edit', items: [
            { label: 'Undo', does: () => undo(), keys: 'Ctrl Z' },
            { label: 'Redo', does: () => undo(true), keys: 'Ctrl Y' },
            { label: 'Undo the last change to the cells', does: () => go(notebook.undo(), false), keys: 'Z', disabled: !notebook.canUndo() },
            { label: 'Cut cell', does: () => cut(chosen!.id), keys: 'X', disabled: !chosen, gap: true },
            { label: 'Copy cell', does: () => copy(chosen!.id), keys: 'C', disabled: !chosen },
            { label: 'Paste below', does: () => paste(chosen?.id), keys: 'V' },
            { label: 'Delete cell', does: () => actions.remove(chosen!.id), keys: 'D D', disabled: !chosen },
            { label: 'Move up', does: () => actions.move(chosen!.id, -1), disabled: place < 1, gap: true },
            { label: 'Move down', does: () => actions.move(chosen!.id, 1), disabled: place + 1 >= cells.length },
            { label: 'Split at the cursor', does: () => actions.split(chosen!.id), keys: 'Ctrl Shift -', disabled: !chosen },
            { label: 'Merge with next', does: () => actions.merge(chosen!.id), keys: 'Shift M', disabled: place + 1 >= cells.length },
            { label: 'Find and replace', does: find, keys: 'Ctrl F', gap: true },
            { label: 'Clear all outputs', does: () => notebook.clearOutputs(), disabled: !cells.some((cell) => cell.state === 'idle' && cell.outputs.length) }
        ] },
        { name: 'View', items: [
            ...(['outline', 'files'] as const).map((tab) => ({ label: tab === 'files' ? 'Files' : 'Outline', checked: side && sideTab === tab, does: () => {
                setSide(!(side && sideTab === tab));
                setSideTab(tab);
            } })),
            ...(['variables', 'help'] as const).map((tab) => ({
                label: tab === 'help' ? 'Help on code' : 'Variables', checked: panel && panelTab === tab, ...(tab === 'help' && { keys: 'Shift Tab' }), does: () => {
                    setPanel(!(panel && panelTab === tab));
                    setPanelTab(tab);
                }
            })),
            { label: 'Line numbers', does: () => setNumbers(!numbers), keys: 'L', checked: numbers, gap: true },
            { label: allHidden('source') ? 'Show all code' : 'Hide all code', does: () => hideAll('source'), disabled: !code.length },
            { label: allHidden('outputs') ? 'Show all outputs' : 'Hide all outputs', does: () => hideAll('outputs'), disabled: !code.length },
            { label: section && isFolded(section) ? 'Show this section' : 'Fold this section', disabled: !section, does: () => {
                notebook.fold(section!.id, !isFolded(section!));
                focusCell(section!.id, false);
            } },
            ...themes.map((theme, i) => ({ ...theme, label: ['Colours as the system', 'Light colours', 'Dark colours'][i]!, gap: i === 0 }))
        ] },
        { name: 'Run', items: [
            { label: 'Run cell', does: () => actions.run(chosen!.id, 'stay'), keys: 'Ctrl Enter', disabled: !chosen },
            { label: 'Run, go to next', does: () => actions.run(chosen!.id, 'next'), keys: 'Shift Enter', disabled: !chosen },
            { label: 'Run, add below', does: () => actions.run(chosen!.id, 'new'), keys: 'Alt Enter', disabled: !chosen },
            { label: 'Run selected lines', does: () => void kernel.run([chosen!.id], selectionIn(element())?.lines), disabled: chosen?.type !== 'code' },
            { label: 'Run all above', does: () => void kernel.run(cells.slice(0, place).map(({ id }) => id)), disabled: place < 1, gap: true },
            { label: 'Run this and below', does: () => void kernel.run(cells.slice(place).map(({ id }) => id)), disabled: !chosen },
            { label: 'Run all', does: runAll, disabled: !code.length },
            { label: 'Go on if this cell fails', does: () => notebook.letFail(chosen!.id, !mayFail(chosen!)), checked: chosen !== undefined && mayFail(chosen), disabled: chosen?.type !== 'code', gap: true }
        ] },
        { name: 'Kernel', items: [
            { label: 'Stop', does: () => void kernel.interrupt(), keys: 'I I', disabled: status !== 'busy' && !working },
            { label: 'Restart', does: () => void restart(), keys: '0 0', disabled: !started },
            { label: 'Restart and clear', does: () => void restart().then((done) => done && notebook.clearOutputs()), disabled: !started },
            { label: 'Restart and run all', does: () => void restartAndRun(), disabled: !code.length },
            ...specs.map((spec, i) => ({ label: `Use ${spec.displayName}`, does: () => void choose(spec), checked: spec.name === name, gap: i === 0 })),
            { label: 'Reconnect', does: () => void act(() => kernel.reconnect()), disabled: !started, gap: true },
            { label: 'Shut down the kernel', does: () => void shutDown(), disabled: !started }
        ] },
        { name: 'Help', items: [
            { label: 'All commands', does: () => setDialog('commands'), keys: 'Ctrl Shift C' },
            { label: 'Keys', does: () => setDialog('keys'), keys: 'H' },
            { label: 'Guide', does: GUIDE },
            ...MANUALS[key] ? [{ label: `${spoken} documentation`, does: MANUALS[key] }] : []
        ] }
    ];

    const pressed = useRef<(event: KeyboardEvent) => void>(undefined);
    pressed.current = (event) => {
        if (!(event.ctrlKey || event.metaKey) || event.altKey) return;
        const letter = event.key.toLowerCase();
        const writes = event.target instanceof Element && event.target.closest('input, textarea, [contenteditable=true]');
        const does = event.shiftKey
            ? letter === 'c' ? () => setDialog('commands') : event.code === 'Minus' && chosen ? () => actions.split(chosen.id) : letter === 'z' && !writes ? () => undo(true) : undefined
            : letter === 's' ? () => void save() : letter === 'f' ? find : writes ? undefined : letter === 'z' ? () => undo() : letter === 'y' ? () => undo(true) : undefined;
        if (!does) return;
        event.preventDefault();
        does();
    };
    useEffect(() => {
        const listen = (event: KeyboardEvent): void => pressed.current?.(event);
        // (before the editor, which has a use of its own for some)
        addEventListener('keydown', listen, true);
        return () => removeEventListener('keydown', listen, true);
    }, []);

    const headings = useMemo(() => cells.flatMap(headingsOf), [cells]);
    const until = new Map(cells.map(({ id }, i) => [id, i]));
    const heading = headings.findLast(({ cellId }) => until.get(cellId)! <= place);
    const folded = foldedCells(cells);
    const folds = new Map<string, number>();
    for (const by of folded.values()) folds.set(by, (folds.get(by) ?? 0) + 1);
    const tool = (icon: 'save' | 'undo' | 'redo' | 'cut' | 'copy' | 'paste' | 'find', label: string, does: () => void, disabled = false): React.JSX.Element =>
        <button className="quiet" title={label} aria-label={label} disabled={disabled} onClick={does}><Icon name={icon} /></button>;
    return (
        <main className="notebook">
            <header>
                <a className="back" href={addressOfFolder(folderOf(path))} aria-label="All files"><Icon name="back" /></a>
                <Brand folder={folderOf(path)} />
                <div className="titles">
                    <div className="title">
                        <h1><button onClick={() => void rename()} disabled={working} title={`${path} (click to rename)`}>{bare}</button></h1>
                        <span className="note" role="status">{saving ? 'Saving…' : dirty ? 'Not saved' : 'Saved'}</span>
                    </div>
                    <MenuBar menus={menus} />
                </div>
                <span className="space" />
                <ThemeMenu />
                <Menu label={`Kernel: ${STATUS[status]}`} className="pill" items={menus[4]!.items}>
                    <span className={`status ${status}`} role="img" aria-label={STATUS[status]} title={STATUS[status]}><Moon language={language ?? '?'} /></span>
                    <span><span className="spoken">{spoken}, </span>{SHORT[status]}</span>
                </Menu>
                <button className="quiet round more" onClick={() => setDialog('commands')} title="All commands" aria-label="All commands"><Icon name="more" /></button>
            </header>
            <div className="toolbar" role="toolbar" aria-label="Notebook">
                {tool('save', 'Save (Ctrl+S)', () => void save(), !dirty || saving)}<hr />
                {tool('undo', 'Undo', () => undo())}{tool('redo', 'Redo', () => undo(true))}<hr />
                {tool('cut', 'Cut cell', () => cut(chosen!.id), !chosen)}{tool('copy', 'Copy cell', () => copy(chosen!.id), !chosen)}{tool('paste', 'Paste below', () => paste(chosen?.id))}<hr />
                <button className="quiet" onClick={() => add('code')} title="Add code below"><Icon name="add" />Code</button>
                <button className="quiet" onClick={() => add('markdown')} title="Add text below"><Icon name="add" />Text</button>
                <label className="kind">Cell <select value={chosen?.type ?? 'code'} disabled={!chosen} aria-label="Kind of cell" onChange={(event) => notebook.setType(chosen!.id, event.target.value as CellType)}>
                    <option value="code">Code</option>
                    <option value="markdown">Text</option>
                    <option value="raw">Raw</option>
                </select></label>
                <span className="space" />
                {tool('find', 'Find and replace (Ctrl+F)', find)}<hr />
                <button className="quiet" onClick={() => void kernel.interrupt()} disabled={status !== 'busy' && !working}><Icon name="stop" />Stop</button>
                <button className="quiet" onClick={() => void restart()} disabled={!started}>Restart</button>
                <button className="main" onClick={runAll} disabled={!code.length}><Icon name="play" />Run all</button>
            </div>
            {dialog === 'keys' && <Shortcuts onClose={() => setDialog(undefined)} />}
            {dialog === 'commands' && <Commands menus={menus} onClose={() => setDialog(undefined)} />}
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
            {finding && <FindBar wanted={wanted} matches={matches} at={current} setWanted={(text) => {
                setWanted(text);
                setMatchAt(0);
            }} go={(by) => setMatchAt((current + by + matches.length) % matches.length)} replace={(by, all) => {
                notebook.rewrite(replaced(cells, all ? matches : [matches[current]!], by));
                // On to the next, and not into what was just put there
                if (!all && by.toLowerCase().includes(wanted.toLowerCase())) setMatchAt(current + 1);
                else setMatchAt(current);
            }} onClose={() => {
                setFinding(false);
                if (chosen) focusCell(chosen.id, false);
            }} />}
            <div className="middle">
                {side && <Side path={path} headings={headings} at={heading} tab={sideTab} setTab={setSideTab} onClose={() => setSide(false)} go={({ cellId, index }) => {
                    if (small) setSide(false);
                    go(cellId, false);
                    document.getElementById(cellId)?.querySelectorAll('.rendered :is(h1, h2, h3, h4, h5, h6)')[index]?.scrollIntoView({ block: 'start' });
                }} />}
                <div className="cells" onFocus={(event) => {
                    const id = event.target.closest('.cell')?.id;
                    if (id) setChosen(id);
                }}>
                    <div className="line">
                        {cells.map((cell) => !folded.has(cell.id) && <CellView key={cell.id} cell={cell} language={language} actions={actions} chosen={cell === chosen}
                            marks={marks.get(cell.id)} numbers={numbers} folds={folds.get(cell.id) ?? 0} />)}
                        <div className="add">
                            <button onClick={() => focusCell(notebook.add('code', cells.length))} aria-label="Add code"><Icon name="add" />Code</button>
                            <button onClick={() => focusCell(notebook.add('markdown', cells.length))} aria-label="Add text"><Icon name="add" />Text</button>
                        </div>
                    </div>
                </div>
                {panel && <Panel kernel={kernel} state={kernelState} help={help} tab={panelTab} setTab={setPanelTab} onClose={() => setPanel(false)} />}
            </div>
            <div className="bottom">
                <button onClick={() => add('code')}>Add cell</button>
                {working ? <button className="main" onClick={() => void kernel.interrupt()}><Icon name="stop" />Stop it</button>
                    : <button className="main" disabled={!chosen} onClick={() => actions.run(chosen!.id, 'stay')}><Icon name="play" />Run this cell</button>}
                <button onClick={() => {
                    setPanelTab('variables');
                    setPanel(!panel || panelTab !== 'variables');
                }}>Variables</button>
            </div>
        </main>
    );
}
