// Markdown cells and outputs, with maths. HTML in them is shown as it is written, not taken as HTML: it would be part of
// this page, and could do all that the reader can.
import MarkdownIt from 'markdown-it';

type Katex = typeof import('katex').default;
let katex: Katex | undefined;

/** Whether there may be maths in it, so that KaTeX is worth loading. */
export const hasMath = (text: string): boolean => /\$|\\begin\{/.test(text);

export async function loadKatex(): Promise<void> {
    if (katex) return;
    const [module] = await Promise.all([import('katex'), import('katex/dist/katex.min.css')]);
    katex = module.default;
}

// (a new line is one in what is shown, too: who writes a cell expects to see the lines that they wrote)
const markdown = new MarkdownIt({ html: false, linkify: true, breaks: true });

function renderMath(tex: string, displayMode: boolean): string {
    if (!katex) return `<code>${markdown.utils.escapeHtml(tex)}</code>`;
    return katex.renderToString(tex, { displayMode, throwOnError: false });
}

/** Where the `$…$` that starts at `start` ends (the closing sign's place), or -1: "$5 and $6" has no maths in it. */
export function endOfInlineMath(text: string, start: number): number {
    if (!/\S/.test(text[start + 1] ?? '')) return -1;
    for (let i = start + 1; i < text.length; i++) {
        if (text[i] === '\\') i++;
        else if (text[i] === '$') return i > start + 1 && /\S/.test(text[i - 1]!) && !/\d/.test(text[i + 1] ?? '') ? i : -1;
    }
    return -1;
}

markdown.inline.ruler.before('escape', 'math', (state, silent) => {
    if (state.src[state.pos] !== '$') return false;
    const display = state.src[state.pos + 1] === '$';
    const from = state.pos + (display ? 2 : 1);
    const end = display ? state.src.indexOf('$$', from) : endOfInlineMath(state.src, state.pos);
    if (end <= from || end >= state.posMax) return false;
    if (!silent) {
        const token = state.push('math', '', 0);
        token.content = state.src.slice(from, end);
        token.meta = { display };
    }
    state.pos = end + (display ? 2 : 1);
    return true;
});

// $$ … $$ or \begin{…} … \end{…}, starting a line: over several lines, blank ones and those that look like lists too
markdown.block.ruler.before('fence', 'math', (state, startLine, endLine, silent) => {
    const first = state.src.slice(state.bMarks[startLine]! + state.tShift[startLine]!, state.eMarks[startLine]);
    if (!/^(?:\$\$|\\begin\{)/.test(first)) return false;
    const text = state.getLines(startLine, endLine, state.blkIndent, false);
    const found = /^\s*\$\$([^]+?)\$\$[ \t]*(?:\n|$)/.exec(text) ?? /^\s*(\\begin\{([a-z]+\*?)\}[^]*?\\end\{\2\})[ \t]*(?:\n|$)/.exec(text);
    if (!found) return false;
    if (silent) return true;
    const token = state.push('math', '', 0);
    token.block = true;
    token.content = found[1]!;
    token.meta = { display: true };
    state.line = startLine + found[0].replace(/\n$/, '').split('\n').length;
    token.map = [startLine, state.line];
    return true;
}, { alt: ['paragraph', 'blockquote', 'list'] });

markdown.renderer.rules.math = (tokens, i) => renderMath(tokens[i]!.content, (tokens[i]!.meta as { display: boolean }).display);

markdown.renderer.rules.link_open = (tokens, i, options, _env, self) => {
    if (!String(tokens[i]!.attrGet('href')).startsWith('#')) {
        tokens[i]!.attrSet('target', '_blank');
        tokens[i]!.attrSet('rel', 'noopener noreferrer');
    }
    return self.renderToken(tokens, i, options);
};

/** `image`: the address for a picture's name in the text (a file beside the notebook, an attachment). */
export function renderMarkdown(text: string, image: (source: string) => string = (source) => source): string {
    const tokens = markdown.parse(text, {});
    for (const token of tokens) {
        for (const child of token.children ?? []) if (child.type === 'image') child.attrSet('src', image(String(child.attrGet('src') ?? '')));
    }
    return markdown.renderer.render(tokens, markdown.options, {});
}

export function renderLatex(tex: string): string {
    return renderMath(tex.trim().replace(/^\$\$?|\$\$?$/g, ''), true);
}
