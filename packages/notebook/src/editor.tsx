// The code editor (CodeMirror 6). Nothing else in the page knows which one it is.
import { useEffect, useLayoutEffect, useRef } from 'react';
import { acceptCompletion, autocompletion, closeCompletion, type CompletionContext, type CompletionResult, selectedCompletion, startCompletion } from '@codemirror/autocomplete';
import { defaultKeymap, history, historyKeymap, indentWithTab, redo, redoDepth, undo, undoDepth } from '@codemirror/commands';
import { python } from '@codemirror/lang-python';
import { bracketMatching, HighlightStyle, indentOnInput, indentUnit, type Language, LanguageSupport, StreamLanguage, syntaxHighlighting } from '@codemirror/language';
import { css } from '@codemirror/legacy-modes/mode/css';
import { javascript, json } from '@codemirror/legacy-modes/mode/javascript';
import { r } from '@codemirror/legacy-modes/mode/r';
import { shell } from '@codemirror/legacy-modes/mode/shell';
import { standardSQL } from '@codemirror/legacy-modes/mode/sql';
import { html, xml } from '@codemirror/legacy-modes/mode/xml';
import { yaml } from '@codemirror/legacy-modes/mode/yaml';
import { Annotation, Compartment, EditorState, type Extension, Prec, StateEffect, StateField, Transaction } from '@codemirror/state';
import { Decoration, type DecorationSet, EditorView, keymap, lineNumbers, placeholder } from '@codemirror/view';
import { highlightCode, tags } from '@lezer/highlight';
import type { Completions } from './completion.ts';

const colors = HighlightStyle.define([
    { tag: [tags.keyword, tags.operatorKeyword, tags.modifier], color: 'var(--code-keyword)' },
    { tag: [tags.string, tags.special(tags.string)], color: 'var(--code-string)' },
    { tag: [tags.number, tags.bool, tags.atom, tags.null], color: 'var(--code-number)' },
    { tag: tags.comment, color: 'var(--code-comment)', fontStyle: 'italic' },
    { tag: [tags.function(tags.variableName), tags.function(tags.definition(tags.variableName))], color: 'var(--code-function)' },
    { tag: [tags.className, tags.typeName], color: 'var(--code-type)' }
]);

const look = EditorView.theme({
    '&': { fontSize: '13px' },
    '&.cm-focused': { outline: 'none' },
    '.cm-scroller': { fontFamily: 'var(--mono)', lineHeight: '1.6' },
    '.cm-content': { padding: '11px 0', caretColor: 'var(--text)' },
    '.cm-tooltip': { backgroundColor: 'var(--back)', color: 'var(--text)', border: '1px solid var(--line)', borderRadius: '6px' },
    '.cm-tooltip.cm-tooltip-autocomplete > ul': { fontFamily: 'var(--mono)', maxHeight: '15em' },
    '.cm-tooltip.cm-tooltip-autocomplete > ul > li[aria-selected]': { backgroundColor: 'var(--chosen)', color: 'var(--text)' },
    '.cm-line': { padding: '0 14px' }
});

/** For a file of its own, and not a cell. */
const wholeLook = EditorView.theme({
    '&': { height: '100%' },
    '.cm-gutters': { backgroundColor: 'transparent', color: 'var(--dim)', border: '0', paddingLeft: '10px' }
});

/** A cell's language by its name, a file's by its ending. */
function languageOf(name: string | undefined): Language | LanguageSupport | undefined {
    switch (name?.toLowerCase()) {
        case 'python': case 'py': return python();
        case 'r': return StreamLanguage.define(r);
        case 'js': case 'mjs': case 'ts': return StreamLanguage.define(javascript);
        case 'json': return StreamLanguage.define(json);
        case 'css': return StreamLanguage.define(css);
        case 'html': case 'htm': return StreamLanguage.define(html);
        case 'xml': case 'svg': return StreamLanguage.define(xml);
        case 'yml': case 'yaml': return StreamLanguage.define(yaml);
        case 'sql': return StreamLanguage.define(standardSQL);
        case 'sh': return StreamLanguage.define(shell);
        default: return undefined;
    }
}

const extensionOf = (name: string | undefined): Extension => {
    const language = languageOf(name);
    return !language ? [] : /^py/i.test(name!) ? [language, indentUnit.of('    ')] : language;
};

/** A place in a text that is marked, as one that was searched for. */
export interface Mark {
    from: number;
    to: number;
    /** The one that the reader is at. */
    current: boolean;
}
/** A change that comes from the notebook, and not from the writer: it is undone there, too. */
const fromNotebook = Annotation.define<boolean>();
const setMarks = StateEffect.define<readonly Mark[]>();
const marked = StateField.define<DecorationSet>({
    create: () => Decoration.none,
    update: (marks, transaction) => {
        const { length } = transaction.state.doc;
        for (const effect of transaction.effects) {
            if (effect.is(setMarks)) return Decoration.set(effect.value.filter(({ from, to }) => from < to && to <= length).map(({ from, to, current }) =>
                Decoration.mark({ class: current ? 'found here' : 'found' }).range(from, to)));
        }
        return marks.map(transaction.changes);
    },
    provide: (field) => EditorView.decorations.from(field)
});

/** Lines as an editor knows them. */
const settled = (text: string): string => text.replace(/\r\n?/g, '\n');

interface EditorProps {
    /** What the editor holds: in a cell it follows, when this is changed from elsewhere. */
    text: string;
    marks?: readonly Mark[] | undefined;
    /** With numbers beside the lines, in a cell. */
    numbers?: boolean | undefined;
    /** A whole file: with the numbers of its lines, and without the keys that a cell has. */
    whole?: boolean;
    language: string | undefined;
    label: string;
    /** Shown while there is no text. */
    hint?: string | undefined;
    focused?: boolean;
    onChange: (text: string) => void;
    onRun?: (then: AfterRun) => void;
    /** Escape: the cell itself is chosen, not its text. */
    onLeave?: () => void;
    /** The arrows, out of the first line or the last. */
    onStep?: (by: -1 | 1) => void;
    complete?: (code: string, at: number) => Promise<Completions | undefined>;
    /** Shift+Tab */
    onHelp?: (code: string, at: number) => void;
}

/** Ctrl/Cmd+Enter stays, Shift+Enter goes to the next cell, Alt+Enter to a new one. */
export type AfterRun = 'stay' | 'next' | 'new';

/** Asked without a Tab: after two letters of a name, or what comes between two names. */
const BEGUN = /[\p{L}_][\p{L}\w]|(?:[\p{L}_][\p{L}\w]*|[)\]])[.$@]|::/u;

export function Editor(props: EditorProps): React.JSX.Element {
    const place = useRef<HTMLDivElement>(null);
    const latest = useRef(props);
    const editor = useRef<EditorView>(undefined);
    const numbering = useRef(new Compartment());
    latest.current = props;
    const { language, label, whole, hint, text, marks, numbers } = props;
    useEffect(() => {
        const run = (then: AfterRun) => (view: EditorView) => {
            closeCompletion(view);
            latest.current.onRun?.(then);
            return true;
        };
        const step = (by: -1 | 1) => ({ state }: EditorView) => {
            const { main } = state.selection;
            if (!main.empty || state.doc.lineAt(main.head).number !== (by < 0 ? 1 : state.doc.lines)) return false;
            latest.current.onStep?.(by);
            return true;
        };
        /** The cursor is after something, not in a line's indentation. */
        const afterText = ({ state }: EditorView): boolean => {
            const { main } = state.selection;
            return main.empty && /\S/.test(state.sliceDoc(state.doc.lineAt(main.head).from, main.head));
        };
        /** Enter starts a new line when the word is there already, instead of putting it there once more. */
        const written = (view: EditorView): boolean => {
            const label = selectedCompletion(view.state)?.label;
            const { head } = view.state.selection.main;
            if (label && view.state.sliceDoc(0, head).endsWith(label)) closeCompletion(view);
            return false;
        };
        const complete = async (context: CompletionContext): Promise<CompletionResult | null> => {
            if (!context.explicit && !context.matchBefore(BEGUN)) return null;
            const found = await latest.current.complete?.(context.state.doc.toString(), context.pos);
            return found ? { ...found, validFor: /^[\p{L}\w.]*$/u } : null;
        };
        const view = editor.current = new EditorView({
            parent: place.current!,
            state: EditorState.create({
                doc: latest.current.text,
                extensions: [
                    whole ? [lineNumbers(), wholeLook] : Prec.highest(keymap.of([{ key: 'Shift-Enter', run: run('next') }, { key: 'Mod-Enter', run: run('stay') }, { key: 'Ctrl-Enter', run: run('stay') }, { key: 'Alt-Enter', run: run('new') }, { key: 'Enter', run: written }])),
                    history(),
                    bracketMatching(),
                    indentOnInput(),
                    syntaxHighlighting(colors),
                    autocompletion({ override: [complete] }),
                    // Tab completes a word and else indents; Escape leaves the text, for those who use the keyboard alone
                    whole ? [] : keymap.of([
                        { key: 'Escape', run: () => (latest.current.onLeave?.(), true) },
                        { key: 'ArrowUp', run: step(-1) },
                        { key: 'ArrowDown', run: step(1) },
                        {
                            key: 'Tab',
                            run: (view) => acceptCompletion(view) || Boolean(latest.current.complete) && afterText(view) && startCompletion(view),
                            shift: (view) => {
                                const { onHelp } = latest.current;
                                if (!onHelp || !afterText(view)) return false;
                                closeCompletion(view);
                                onHelp(view.state.doc.toString(), view.state.selection.main.head);
                                return true;
                            }
                        }
                    ]),
                    keymap.of([...defaultKeymap, ...historyKeymap, indentWithTab]),
                    extensionOf(language),
                    look,
                    marked,
                    numbering.current.of(!whole && latest.current.numbers ? lineNumbers() : []),
                    hint ? placeholder(hint) : [],
                    EditorView.contentAttributes.of({ 'aria-label': label }),
                    EditorView.updateListener.of((update) => {
                        if (update.docChanged && !update.transactions.some((one) => one.annotation(fromNotebook))) latest.current.onChange(update.state.doc.toString());
                    })
                ]
            })
        });
        if (latest.current.focused) view.focus();
        return () => view.destroy();
    }, [language, label, whole, hint]);
    useLayoutEffect(() => {
        const view = editor.current;
        const now = view?.state.doc.toString();
        const next = settled(text);
        if (whole || !view || now === undefined || now === next) return;
        // Only what is another: the cursor stays where it is
        const shorter = Math.min(now.length, next.length);
        let from = 0;
        while (from < shorter && now[from] === next[from]) from++;
        let same = 0;
        while (same < shorter - from && now[now.length - 1 - same] === next[next.length - 1 - same]) same++;
        view.dispatch({ changes: { from, to: now.length - same, insert: next.slice(from, next.length - same) }, annotations: [fromNotebook.of(true), Transaction.addToHistory.of(false)] });
    }, [text, whole]);
    useEffect(() => {
        const view = editor.current!;
        const at = marks?.find(({ current }) => current);
        if (!marks?.length && !view.state.field(marked).size) return;
        view.dispatch({ effects: setMarks.of(marks ?? []) });
        if (at && at.to <= view.state.doc.length) view.dispatch({ effects: EditorView.scrollIntoView(at.from, { y: 'center' }) });
    }, [marks, language, label, hint]);
    useEffect(() => {
        if (!whole) editor.current!.dispatch({ effects: numbering.current.reconfigure(numbers ? lineNumbers() : []) });
    }, [numbers, whole, language, label, hint]);
    return <div className="editor" ref={place} />;
}

// ---- what the page does with the editor inside an element of its own ----

const viewIn = (element: Element | null | undefined): EditorView | undefined => {
    const editor = element?.querySelector<HTMLElement>('.cm-editor');
    return editor ? EditorView.findFromDOM(editor) ?? undefined : undefined;
};

/** Where the cursor is, and the lines that are chosen, whole; undefined when there is no editor. */
export function selectionIn(element: Element | null | undefined): { at: number; lines: string } | undefined {
    const view = viewIn(element);
    if (!view) return undefined;
    const { main } = view.state.selection;
    return { at: main.head, lines: view.state.sliceDoc(view.state.doc.lineAt(main.from).from, view.state.doc.lineAt(main.to).to) };
}

/** Puts the cursor where the pointer is. */
export function pointIn(element: Element | null | undefined, x: number, y: number): void {
    const view = viewIn(element);
    if (view) view.dispatch({ selection: { anchor: view.posAtCoords({ x, y }, false) } });
}

/** Undoes (or redoes) what was written there last. Returns whether there was something. */
export function undoIn(element: Element | null | undefined, again = false): boolean {
    const view = viewIn(element);
    if (!view || !(again ? redoDepth : undoDepth)(view.state)) return false;
    return (again ? redo : undo)(view);
}

/** Puts marks around the chosen text (`**`), or one before each of its lines (`- `). */
export function markIn(element: Element | null | undefined, before: string, after?: string): void {
    const view = viewIn(element);
    if (!view) return;
    const { state } = view;
    const { from, to } = state.selection.main;
    if (after !== undefined) {
        view.dispatch({ changes: [{ from, insert: before }, { from: to, insert: after }], selection: { anchor: from + before.length, head: to + before.length } });
    } else {
        const lines: { from: number; insert: string }[] = [];
        for (let n = state.doc.lineAt(from).number; n <= state.doc.lineAt(to).number; n++) lines.push({ from: state.doc.line(n).from, insert: before });
        const changes = state.changes(lines);
        view.dispatch({ changes, selection: { anchor: changes.mapPos(from, 1), head: changes.mapPos(to, 1) } });
    }
    view.focus();
}

/** Code in its colours, as HTML, and the style sheet that it needs. */
export function coloredCode(code: string, name: string | undefined): { html: string; css: string } {
    const escaped = (text: string): string => text.replace(/[&<>]/g, (sign) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' })[sign]!);
    const language = languageOf(name);
    if (!language) return { html: escaped(code), css: '' };
    let html = '';
    const { parser } = language instanceof LanguageSupport ? language.language : language;
    highlightCode(code, parser.parse(code), colors, (text, classes) => {
        html += classes ? `<span class="${classes}">${escaped(text)}</span>` : escaped(text);
    }, () => {
        html += '\n';
    });
    return { html, css: colors.module?.getRules() ?? '' };
}
