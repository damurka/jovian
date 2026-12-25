// What the start page, the files and the notebooks share: icons, menus, and questions to the reader.
import { useCallback, useEffect, useRef, useState, useSyncExternalStore } from 'react';
import { setTheme, type Theme, useTheme } from './theme.ts';

const ICONS = {
    add: 'M12 5v14M5 12h14',
    more: 'M5 12h.01M12 12h.01M19 12h.01',
    refresh: 'M20 11a8 8 0 1 0-2.3 6.3M20 5v6h-6',
    upload: 'M12 16V4M7 9l5-5 5 5M4 20h16',
    folder: 'M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2.5h8.5A1.5 1.5 0 0 1 21 9v8.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 17.5z',
    newFolder: 'M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2.5h8.5A1.5 1.5 0 0 1 21 9v8.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 17.5zM12 10.5v5M9.5 13h5',
    notebook: 'M6 3.5h12A1.5 1.5 0 0 1 19.5 5v14a1.5 1.5 0 0 1-1.5 1.5H6zM6 3.5v17M3.5 8H7M3.5 12H7M3.5 16H7M10.5 8.5h5M10.5 12h5',
    file: 'M6.5 3.5H14l4.5 4.5v11a1.5 1.5 0 0 1-1.5 1.5H6.5A1.5 1.5 0 0 1 5 19V5a1.5 1.5 0 0 1 1.5-1.5zM14 3.5V8h4.5M8.5 12.5h6M8.5 16h4',
    image: 'M4.5 4.5h15v15h-15zM4.5 16l4-4 3.5 3.5 2.5-2.5 5 4.5M15 8.7h.01',
    play: 'M8 5.5v13l10.5-6.5z',
    stop: 'M7 7h10v10H7z',
    restart: 'M4 11a8 8 0 1 1 2.3 6.3M4 5v6h6',
    power: 'M12 4v8M7.5 6.5a7.5 7.5 0 1 0 9 0',
    keyboard: 'M3.5 7h17v10.5h-17zM7 10.5h.01M10.3 10.5h.01M13.7 10.5h.01M17 10.5h.01M8 14h8',
    remove: 'M5 7h14M10 7V4.5h4V7M7 7l1 12.5h8L17 7M10.5 10.5v5.5M13.5 10.5v5.5',
    up: 'M12 19V5M6 11l6-6 6 6',
    down: 'M12 5v14M6 13l6 6 6-6',
    close: 'M6 6l12 12M18 6L6 18',
    save: 'M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6',
    undo: 'M9 7l-4 4 4 4M5 11h9a5 5 0 0 1 0 10h-3',
    redo: 'M15 7l4 4-4 4M19 11h-9a5 5 0 0 0 0 10h3',
    cut: 'M6 4l12 12M18 4L6 16M7.5 18a2.5 2.5 0 1 1-5 0 2.5 2.5 0 0 1 5 0zM21.5 18a2.5 2.5 0 1 1-5 0 2.5 2.5 0 0 1 5 0z',
    copy: 'M9 9h11v11H9zM15 9V4H4v11h5',
    done: 'M5 12.5l4.5 4.5L19 7.5',
    hide: 'M4 4l16 16M10 6.3A9.6 9.6 0 0 1 12 6c5 0 8 4 9 6a14 14 0 0 1-2.6 3.4M6.3 7.8A14 14 0 0 0 3 12c1 2 4 6 9 6a9.4 9.4 0 0 0 4.4-1.1M10 10a2.8 2.8 0 0 0 4 4',
    picture: 'M12 4v11M7.5 10.5L12 15l4.5-4.5M5 20h14',
    larger: 'M14 4h6v6M20 4l-7 7M10 20H4v-6M4 20l7-7',
    paste: 'M8 5H5v15h14V5h-3M8 3h8v4H8z',
    find: 'M16 16l5 5M18 10.5a7.5 7.5 0 1 1-15 0 7.5 7.5 0 0 1 15 0z',
    colours: 'M12 3.5a8.5 8.5 0 1 1 0 17a8.5 8.5 0 1 1 0-17zM12 3.5a8.5 8.5 0 1 0 0 17z',
    back: 'M15 5l-7 7 7 7',
    fold: 'M7 10l5 5 5-5',
    split: 'M4 12h16M12 9V3M9 5.5l3-3 3 3M12 15v6M9 18.5l3 3 3-3',
    merge: 'M4 12h16M12 3v6M9 6.5l3 3 3-3M12 21v-6M9 17.5l3-3 3 3'
};
export type IconName = keyof typeof ICONS;

export const Icon = ({ name }: { name: IconName }): React.JSX.Element => (
    <svg className={`icon icon-${name}`} viewBox="0 0 24 24" aria-hidden="true"><path d={ICONS[name]} /></svg>
);

export interface MenuItem {
    label: string;
    /** What it does, or the address it leads to. */
    does: (() => void) | string;
    download?: boolean;
    danger?: boolean;
    disabled?: boolean;
    /** The keys that do the same. */
    keys?: string;
    /** Something of another kind than what is above it. */
    gap?: boolean;
    /** One that is on or off. */
    checked?: boolean;
}

/** The moon that runs the language, in its colour on the site. */
export const Moon = ({ language }: { language: string }): React.JSX.Element => (
    <span className={`moon ${moonOf(language)}`} aria-hidden="true">{/^r$/i.test(language) ? 'R' : language.slice(0, 1).toUpperCase() + language.slice(1, 2)}</span>
);
export const moonOf = (language: string | undefined): string => /^(r|python|stata)$/i.test(language ?? '') ? language!.toLowerCase() : '';

/** A button that shows a list of things to do. */
export function Menu({ label, items, children, className, state }: {
    label: string; items: MenuItem[]; children: React.ReactNode; className?: string;
    /** Whether it is open, and what changes that, where the menu does not see to it by itself. */
    state?: [boolean, (open: boolean) => void];
}): React.JSX.Element {
    const own = useState(false);
    const [open, setOpen] = state ?? own;
    const place = useRef<HTMLDivElement>(null);
    useEffect(() => {
        if (!open) return;
        const list = place.current!.querySelector<HTMLElement>('.menu')!;
        // Upwards, where there is no room below
        if (list.getBoundingClientRect().bottom > innerHeight) list.classList.add('above');
        list.querySelector<HTMLElement>('a, button:enabled')?.focus({ preventScroll: true });
        const outside = (event: Event): void => {
            if (!place.current?.contains(event.target as Node)) setOpen(false);
        };
        addEventListener('pointerdown', outside);
        return () => removeEventListener('pointerdown', outside);
    }, [open]);
    const onKeyDown = (event: React.KeyboardEvent): void => {
        if (!open) return;
        const step = { ArrowDown: 1, ArrowUp: -1 }[event.key];
        if (event.key === 'Escape') {
            setOpen(false);
            place.current?.querySelector('button')?.focus();
        } else if (step) {
            const all = [...place.current!.querySelectorAll<HTMLElement>('.menu :is(a, button:enabled)')];
            all.at((all.indexOf(document.activeElement as HTMLElement) + step) % all.length)?.focus();
        } else {
            return;
        }
        event.preventDefault();
        event.stopPropagation();
    };
    return (
        <div className="menu-place" ref={place} onKeyDown={onKeyDown}
            onBlur={(event) => event.relatedTarget && !place.current?.contains(event.relatedTarget) && setOpen(false)}>
            <button className={className} aria-label={label} title={state ? undefined : label} aria-expanded={open} onClick={() => setOpen(!open)}>{children}</button>
            {open && (
                <div className="menu">
                    {items.map(({ label: text, does, download, danger, disabled, keys, gap, checked }) => {
                        const className = [danger && 'danger', gap && 'gap'].filter(Boolean).join(' ') || undefined;
                        const inside = <><span>{text}</span>{keys && <kbd>{keys}</kbd>}{checked && <span aria-hidden="true">✓</span>}</>;
                        return typeof does === 'string'
                            ? <a key={text} className={className} href={does} {...(download ? { download: '' } : { target: '_blank', rel: 'noopener' })} onClick={() => setOpen(false)}>{inside}</a>
                            : <button key={text} disabled={disabled} className={className} aria-pressed={checked} onClick={() => {
                                setOpen(false);
                                does();
                            }}>{inside}</button>;
                    })}
                </div>
            )}
        </div>
    );
}

export interface NamedMenu {
    name: string;
    items: MenuItem[];
}

/** Menus side by side: with one open, the pointer or the arrows go on to the next. */
export function MenuBar({ menus }: { menus: NamedMenu[] }): React.JSX.Element {
    const [open, setOpen] = useState<string>();
    return (
        <nav className="menu-bar" aria-label="Menus" onKeyDown={(event) => {
            const step = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
            if (!step || open === undefined) return;
            event.preventDefault();
            setOpen(menus.at((menus.findIndex(({ name }) => name === open) + step) % menus.length)!.name);
        }}>
            {menus.map(({ name, items }) => (
                <span key={name} onPointerEnter={(event) => event.pointerType === 'mouse' && open !== undefined && setOpen(name)}>
                    <Menu label={name} items={items} state={[open === name, (now) => setOpen((before) => now ? name : before === name ? undefined : before)]}>{name}</Menu>
                </span>
            ))}
        </nav>
    );
}

/** A choice that this browser keeps. */
export function useKept(key: string, otherwise: boolean): [boolean, (value: boolean) => void] {
    const [value, setValue] = useState(() => {
        try {
            const kept = localStorage.getItem(`jovian-${key}`);
            return kept === null ? otherwise : kept === 'yes';
        } catch {
            return otherwise;
        }
    });
    const keep = useCallback((now: boolean) => {
        setValue(now);
        try {
            localStorage.setItem(`jovian-${key}`, now ? 'yes' : 'no');
        } catch { /* then for as long as the page is open */ }
    }, [key]);
    return [value, keep];
}

/** A dialog that is open for as long as it is there. */
export function Dialog({ label, className, onClose, children }: { label: string; className?: string; onClose: () => void; children: React.ReactNode }): React.JSX.Element {
    const dialog = useRef<HTMLDialogElement>(null);
    useEffect(() => dialog.current?.showModal(), []);
    return (
        <dialog ref={dialog} className={className} aria-label={label} onClose={onClose}
            onClick={(event) => event.target === event.currentTarget && event.currentTarget.close()}>{children}</dialog>
    );
}

interface Asked {
    title: string;
    text?: string;
    /** A text is asked for, and this is there to begin with. */
    field?: { label: string; value: string };
    /** What the button says that goes on. */
    action: string;
    danger?: boolean;
}

let asked: (Asked & { answer: (value: string | undefined) => void }) | undefined;
const listeners = new Set<() => void>();
const tell = (): void => {
    for (const listener of listeners) listener();
};

/** The text that was given ('' where none is asked for), or undefined when the reader would rather not. */
export const ask = (question: Asked): Promise<string | undefined> => new Promise((resolve) => {
    asked?.answer(undefined);
    asked = {
        ...question, answer: (value) => {
            asked = undefined;
            tell();
            resolve(value);
        }
    };
    tell();
});

/** Where questions are shown: once in the page. */
export function Questions(): React.JSX.Element | null {
    const question = useSyncExternalStore((listener) => {
        listeners.add(listener);
        return () => void listeners.delete(listener);
    }, () => asked);
    const dialog = useRef<HTMLDialogElement>(null);
    useEffect(() => {
        if (!question) return;
        dialog.current?.showModal();
        const input = dialog.current?.querySelector('input');
        // The name is what is changed, seldom its ending
        input?.setSelectionRange(0, input.value.lastIndexOf('.') > 0 ? input.value.lastIndexOf('.') : input.value.length);
    }, [question]);
    if (!question) return null;
    const { title, text, field, action, danger, answer } = question;
    return (
        <dialog ref={dialog} className="question" aria-label={title} onClose={() => answer(undefined)}>
            <h2>{title}</h2>
            {text && <p>{text}</p>}
            <form onSubmit={(event) => {
                event.preventDefault();
                const given = String(new FormData(event.currentTarget).get('answer') ?? '').trim();
                if (!field || given) answer(given);
            }}>
                {field && <label>{field.label}<input name="answer" defaultValue={field.value} autoFocus autoComplete="off" spellCheck={false} /></label>}
                <div className="answers">
                    <button type="button" onClick={() => answer(undefined)}>Cancel</button>
                    <button className={danger ? 'main danger' : 'main'} autoFocus={!field}>{action}</button>
                </div>
            </form>
        </dialog>
    );
}

const AGES: [Intl.RelativeTimeFormatUnit, number][] = [['day', 86_400_000], ['hour', 3_600_000], ['minute', 60_000]];
const ages = new Intl.RelativeTimeFormat('en', { numeric: 'auto' });

/** "5 minutes ago"; the day, for what is older than a week. */
export function Ago({ time }: { time: string }): React.JSX.Element {
    const date = new Date(time);
    const age = Date.now() - date.getTime();
    const unit = AGES.find(([, length]) => age >= length);
    const text = age > 7 * 86_400_000 ? date.toLocaleDateString('en', { day: 'numeric', month: 'short', year: 'numeric' })
        : unit ? ages.format(-Math.floor(age / unit[1]), unit[0]) : 'just now';
    return <time dateTime={time} title={date.toLocaleString()}>{text}</time>;
}

export function sizeOf(bytes: number): string {
    let size = bytes;
    let unit = 0;
    for (; size >= 1000 && unit < 3; unit++) size /= 1000;
    return `${unit && size < 10 ? size.toFixed(1) : Math.round(size)} ${['B', 'KB', 'MB', 'GB'][unit]}`;
}

const THEMES: [Theme, string][] = [['system', 'As the system'], ['light', 'Light'], ['dark', 'Dark']];
export function useThemes(): MenuItem[] {
    const theme = useTheme();
    return THEMES.map(([name, label]) => ({ label, checked: theme === name, does: () => setTheme(name) }));
}
export const ThemeMenu = (): React.JSX.Element => <Menu label="Colours" className="quiet round" items={useThemes()}><Icon name="colours" /></Menu>;
