// One cell: its text, what can be done with it, and what came out of it.
import { memo, useCallback, useState } from 'react';
import { flushSync } from 'react-dom';
import type { Completions } from './completion.ts';
import { type AfterRun, Editor, type Mark, markIn, pointIn } from './editor.tsx';
import { renderMarkdown } from './markdown.ts';
import { type Cell, type CellType, isFolded, isHidden, type Question, sectionLevel } from './notebook.ts';
import { Outputs, pictureOf, Rendered, textOf } from './outputs.tsx';
import { Dialog, Icon, type IconName, moonOf } from './ui.tsx';

export interface CellActions {
    edit: (id: string, text: string) => void;
    run: (id: string, then: AfterRun) => void;
    /** To the cell above or below, if there is one. */
    step: (id: string, by: -1 | 1, edit: boolean) => void;
    addBelow: (id: string) => void;
    remove: (id: string) => void;
    move: (id: string, by: -1 | 1) => void;
    split: (id: string) => void;
    merge: (id: string) => void;
    setType: (id: string, type: CellType) => void;
    hide: (id: string, what: 'source' | 'outputs', hidden: boolean) => void;
    fold: (id: string, folded: boolean) => void;
    image: (cell: Cell, source: string) => string;
    answer: (id: string, value: string) => void;
    complete: (code: string, at: number) => Promise<Completions | undefined>;
    help: (code: string, at: number) => void;
    /** A key pressed while the cell is chosen, not its text. */
    key: (id: string, event: React.KeyboardEvent) => void;
    onError: (error: unknown) => void;
}

/** `edit`: its text, if it has an editor; else the cell itself, for the keys that are commands. */
export function focusCell(id: string, edit = true): void {
    // Drawn first, and at once: the next key may be there already
    flushSync(() => undefined);
    const element = document.getElementById(id);
    ((edit && element?.querySelector<HTMLElement>('.cm-content')) || element)?.focus();
    element?.scrollIntoView({ block: 'nearest' });
}

/** For input(), readline() and the like. */
function Ask({ question, onAnswer }: { question: Question; onAnswer: (value: string) => void }): React.JSX.Element {
    return (
        <form className="ask" onSubmit={(event) => {
            event.preventDefault();
            onAnswer(String(new FormData(event.currentTarget).get('answer') ?? ''));
        }}>
            <label>
                <span>{question.prompt}</span>
                <input name="answer" type={question.password ? 'password' : 'text'} autoFocus autoComplete="off" spellCheck={false}
                    aria-label={question.prompt || 'The code asks for input'} />
            </label>
            <button className="main">Enter</button>
        </form>
    );
}

const HINTS: Partial<Record<CellType, string>> = {
    markdown: '# A heading, **bold**, *italic*, - a list',
    raw: 'Kept exactly as you type it: never run or formatted'
};

/** Markdown's marks: around the chosen text, or before each line. */
const MARKS: [string, string, string?][] = [['Heading', '## '], ['Bold', '**', '**'], ['Italic', '*', '*'], ['List', '- '], ['Link', '[', '](https://)'], ['Code', '`', '`'], ['Formula', '$', '$']];

const seconds = (ms: number): string => ms < 50 ? 'under 0.1 s' : ms < 59_950 ? `${(ms / 1000).toFixed(1)} s` : `${Math.floor(ms / 60_000)} min ${Math.round(ms % 60_000 / 1000)} s`;

function stateOf({ state, question, took, skipped, outputs, count, source }: Cell, failed: boolean): string {
    if (question) return 'Waiting for you';
    if (state !== 'idle') return state === 'running' ? 'Running' : 'Waiting';
    if (skipped) return 'Skipped: an earlier cell failed';
    if (failed) return took === undefined ? 'Failed' : `Failed, ${seconds(took)}`;
    if (took !== undefined) return seconds(took);
    return count === null && !outputs.length && source.trim() ? 'Not run yet' : '';
}

/** (navigator.clipboard is only there over https and on localhost) */
async function copyText(text: string): Promise<void> {
    if (navigator.clipboard) return navigator.clipboard.writeText(text);
    const field = document.createElement('textarea');
    field.value = text;
    document.body.append(field);
    field.select();
    const done = document.execCommand('copy');
    field.remove();
    if (!done) throw new Error('This browser does not let the page copy.');
}

async function copyOutputs({ outputs }: Cell): Promise<void> {
    const text = outputs.map(textOf).filter(Boolean).join('\n');
    const picture = outputs.map(pictureOf).find((one) => one?.startsWith('data:image/png'));
    if (picture && navigator.clipboard && 'ClipboardItem' in window) {
        const bytes = Uint8Array.from(atob(picture.slice(picture.indexOf(',') + 1)), (character) => character.charCodeAt(0));
        return navigator.clipboard.write([new ClipboardItem({ 'image/png': new Blob([bytes], { type: 'image/png' }) })]);
    }
    return copyText(text);
}

function OutputTools({ cell, actions }: { cell: Cell; actions: CellActions }): React.JSX.Element {
    const [copied, setCopied] = useState(false);
    const [large, setLarge] = useState(false);
    const picture = cell.outputs.map(pictureOf).find(Boolean);
    return (
        <div className="tools" role="toolbar" aria-label="Output">
            {picture && <>
                <button onClick={() => setLarge(true)} title="Make it larger" aria-label="Make it larger"><Icon name="larger" /></button>
                <a href={picture} download={`plot.${/^data:image\/(\w+)/.exec(picture)![1]}`} title="Save picture" aria-label="Save picture"><Icon name="picture" /></a>
            </>}
            <button title={copied ? 'Copied' : 'Copy output'} aria-label={copied ? 'Copied' : 'Copy output'} onClick={() => void copyOutputs(cell).then(() => {
                setCopied(true);
                setTimeout(() => setCopied(false), 1500);
            }, actions.onError)}><Icon name={copied ? 'done' : 'copy'} /></button>
            <button onClick={() => actions.hide(cell.id, 'outputs', true)} title="Hide output" aria-label="Hide output"><Icon name="hide" /></button>
            {large && picture && <Dialog label="The picture" className="large" onClose={() => setLarge(false)}><img src={picture} alt="" /><form method="dialog"><button autoFocus>Close</button></form></Dialog>}
        </div>
    );
}

export const CellView = memo(function CellView({ cell, language, actions, chosen, marks, numbers, folds }: {
    cell: Cell; language: string | undefined; actions: CellActions; chosen: boolean; marks: readonly Mark[] | undefined; numbers: boolean;
    /** How many cells are out of sight, because this one is folded. */
    folds: number;
}): React.JSX.Element {
    // Text is written first, then shown: an empty one is there to be written
    const [editing, setEditing] = useState(!cell.source);
    const { id, type, attachments } = cell;
    const render = useCallback((text: string) => renderMarkdown(text, (source) => actions.image(cell, source)), [actions, attachments]);
    const code = type === 'code';
    const shown = type === 'markdown' && !editing && !marks?.some(({ current }) => current);
    const kind = code ? 'Code' : type === 'raw' ? 'Raw' : 'Text';
    const edit = (): void => {
        setEditing(true);
        focusCell(id);
    };
    const onKeyDown = (event: React.KeyboardEvent): void => {
        if (event.target !== event.currentTarget) return;
        if (event.key !== 'Enter' || event.shiftKey || event.ctrlKey || event.metaKey || event.altKey) return actions.key(id, event);
        event.preventDefault();
        if (code && isHidden(cell, 'source')) actions.hide(id, 'source', false);
        edit();
    };
    const element = (): HTMLElement | null => document.getElementById(id);
    const failed = cell.outputs.at(-1)?.type === 'error';
    const said = code ? stateOf(cell, failed) : type === 'raw' ? 'Raw' : 'Text';
    // As in Jupyter: which of the kernel's runs this was, and * until it is known
    const mark = cell.state === 'idle' ? cell.count : '*';
    const codeHidden = code && isHidden(cell, 'source');
    const folded = isFolded(cell);
    // (pressed, it leaves the focus, and with it the cursor, in the text)
    const tool = (icon: IconName, label: string, does: () => void): React.JSX.Element =>
        <button className={icon} onMouseDown={(event) => event.preventDefault()} onClick={does} title={label} aria-label={label}><Icon name={icon} /></button>;
    return (
        <section className={['cell', type, shown && 'text', cell.state, chosen && 'chosen', failed && 'failed', cell.skipped && 'skipped'].filter(Boolean).join(' ')}
            id={id} tabIndex={shown ? 0 : -1} aria-label={kind} onKeyDown={onKeyDown}>
            <div className="gutter">
                {code && (
                    <button className={`moon run ${moonOf(language)}${cell.count === null ? ' fresh' : ''}`} onClick={() => actions.run(id, 'stay')} title="Run this cell (Ctrl+Enter)" aria-label="Run this cell">
                        {mark !== null && <span>{mark}</span>}<Icon name="play" />
                    </button>
                )}
                {shown && sectionLevel(cell) !== undefined && (
                    <button className={folded ? 'fold closed' : 'fold'} aria-expanded={!folded} onClick={() => actions.fold(id, !folded)}
                        title={folded ? 'Show this section' : 'Fold this section'} aria-label={folded ? 'Show this section' : 'Fold this section'}><Icon name="fold" /></button>
                )}
            </div>
            <div className="body">
                {shown ? (
                    <div className="rendered" onClick={(event) => {
                        // (a link is followed, and text that was marked is to be copied)
                        if ((event.target as Element).closest('a') || !getSelection()?.isCollapsed) return;
                        edit();
                        pointIn(element(), event.clientX, event.clientY);
                    }}>
                        <Rendered text={cell.source.trim() ? cell.source : '*Empty: click to write*'} render={render} />
                    </div>
                ) : codeHidden ? (
                    <p className="hidden-note">Code hidden<button className="quiet" onClick={() => actions.hide(id, 'source', false)}>Show code</button></p>
                ) : (
                    <div className="box">
                        <Editor text={cell.source} language={code ? language : undefined} label={kind} hint={HINTS[type]} focused={editing && Boolean(cell.source)}
                            marks={marks} numbers={numbers && code}
                            onChange={(text) => actions.edit(id, text)}
                            onRun={(then) => {
                                setEditing(false);
                                actions.run(id, then);
                            }}
                            onLeave={() => {
                                setEditing(false);
                                focusCell(id, false);
                            }}
                            onStep={(by) => actions.step(id, by, true)}
                            complete={code ? actions.complete : undefined} onHelp={code ? actions.help : undefined} />
                    </div>
                )}
                {type === 'markdown' && !shown && (
                    <div className="writing" role="toolbar" aria-label="Format" onMouseDown={(event) => event.preventDefault()}>
                        {MARKS.map(([label, before, after]) => <button key={label} onClick={() => markIn(element(), before, after)}>{label}</button>)}
                        <span className="space" />
                        <button className="done" onClick={() => {
                            setEditing(false);
                            focusCell(id, false);
                        }} disabled={!cell.source.trim()} title="Done (Shift+Enter)">Done</button>
                    </div>
                )}
                {folded && folds > 0 && shown && <p className="hidden-note">{folds === 1 ? 'One cell is' : `${folds} cells are`} folded away<button className="quiet" onClick={() => actions.fold(id, false)}>Show</button></p>}
                <div className="corner">
                    {code && chosen && cell.state === 'idle' && cell.count !== null && <span className="count" title="Its number in the order of running">[{cell.count}]</span>}
                    {!shown && !codeHidden && <span className="said">{said}</span>}
                    <div className="cell-tools" role="toolbar" aria-label="Cell">
                        {tool('up', 'Move up', () => actions.move(id, -1))}
                        {tool('down', 'Move down', () => actions.move(id, 1))}
                        {!shown && !codeHidden && tool('split', 'Split at the cursor', () => actions.split(id))}
                        {tool('merge', 'Merge with next', () => actions.merge(id))}
                        {tool('remove', 'Delete', () => actions.remove(id))}
                    </div>
                </div>
                {code && cell.outputs.length > 0 && (isHidden(cell, 'outputs')
                    ? <p className="hidden-note">Output hidden<button className="quiet" onClick={() => actions.hide(id, 'outputs', false)}>Show output</button></p>
                    : <div className="result"><Outputs outputs={cell.outputs} /><OutputTools cell={cell} actions={actions} /></div>)}
                {cell.question && <Ask key={cell.question.header.msg_id} question={cell.question} onAnswer={(value) => actions.answer(id, value)} />}
            </div>
            <button className="insert" onClick={() => actions.addBelow(id)} title="New cell here" aria-label="New cell below"><Icon name="add" /></button>
        </section>
    );
});
