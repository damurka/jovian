// What programs write for a terminal, made fit for a page.

/** Text as a terminal would leave it: "\r" goes back to the line's start (progress bars), "\b" one character. */
export function settle(text: string): string {
    if (!/[\r\b]/.test(text)) return text;
    return text.replace(/\r+\n/g, '\n').split('\n').map((line) => {
        if (!/[\r\b]/.test(line)) return line;
        // Each character with the colours it was written in: another may be written over the one that turned them on
        const cells: { style: string; character: string }[] = [];
        let at = 0;
        let style = '';
        for (const [part] of line.matchAll(/\x1b\[[\d;]*m|[^]/gu)) {
            if (part === '\r') at = 0;
            else if (part === '\b') at = Math.max(0, at - 1);
            else if (part.length > 2) style = /^\x1b\[0*m$/.test(part) ? '' : style + part;
            else cells[at++] = { style, character: part };
        }
        let last = '';
        return cells.map(({ style, character }) => {
            const change = style === last ? '' : `\x1b[0m${style}`;
            last = style;
            return change + character;
        }).join('') + (last === style ? '' : `\x1b[0m${style}`);
    }).join('\n');
}

export interface Span {
    text: string;
    /** CSS classes: "fg1", "bold" … */
    classes: string;
    color?: string;
    background?: string;
}

function paletteColor(n: number): string {
    if (n < 16) return String(n);
    if (n >= 232) return `rgb(${Array(3).fill(8 + (n - 232) * 10).join(',')})`;
    const step = (x: number): number => x === 0 ? 0 : 55 + x * 40;
    return `rgb(${step(Math.floor((n - 16) / 36))},${step(Math.floor((n - 16) / 6) % 6)},${step((n - 16) % 6)})`;
}

/** The pieces of a text with ANSI colours; any other code for a terminal is left out. */
export function colored(text: string): Span[] {
    const spans: Span[] = [];
    let fg: string | undefined, bg: string | undefined, bold = false, italic = false, underline = false;
    const code = /\x1b\[([\d;]*)m|\x1b\[[\d;?]*[A-Za-z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[@-Z\\-_]/g;
    let from = 0;
    const add = (end: number): void => {
        if (end <= from) return;
        const classes = [bold && 'bold', italic && 'italic', underline && 'underline',
            fg && !fg.startsWith('rgb') && `fg${fg}`, bg && !bg.startsWith('rgb') && `bg${bg}`].filter(Boolean).join(' ');
        spans.push({ text: text.slice(from, end), classes, ...(fg?.startsWith('rgb') && { color: fg }), ...(bg?.startsWith('rgb') && { background: bg }) });
    };
    for (const match of text.matchAll(code)) {
        add(match.index);
        from = match.index + match[0].length;
        if (match[1] === undefined) continue;
        const numbers = match[1].split(';').map(Number);
        for (let i = 0; i < numbers.length; i++) {
            const n = numbers[i]!;
            if (n === 0) {
                fg = bg = undefined;
                bold = italic = underline = false;
            } else if (n === 1) bold = true;
            else if (n === 3) italic = true;
            else if (n === 4) underline = true;
            else if (n === 22) bold = false;
            else if (n === 23) italic = false;
            else if (n === 24) underline = false;
            else if (n >= 30 && n <= 37) fg = String(n - 30);
            else if (n === 39) fg = undefined;
            else if (n >= 40 && n <= 47) bg = String(n - 40);
            else if (n === 49) bg = undefined;
            else if (n >= 90 && n <= 97) fg = String(n - 82);
            else if (n >= 100 && n <= 107) bg = String(n - 92);
            else if (n === 38 || n === 48) {
                let color: string | undefined;
                if (numbers[i + 1] === 5) {
                    color = paletteColor(numbers[i + 2] ?? 0);
                    i += 2;
                } else if (numbers[i + 1] === 2) {
                    color = `rgb(${numbers.slice(i + 2, i + 5).join(',')})`;
                    i += 4;
                }
                if (n === 38) fg = color;
                else bg = color;
            }
        }
    }
    add(text.length);
    return spans;
}
