// A notebook as something else: a script, or a web page that needs neither a server nor anything beside it.
import { coloredCode } from './editor.tsx';
import { hasMath, loadKatex, renderMarkdown } from './markdown.ts';
import { type Cell, isHidden, type Output } from './notebook.ts';
import { pictureOf, textOf } from './outputs.tsx';

export function scriptOf(cells: readonly Cell[], language: string | undefined): string {
    const mark = /^stata$/i.test(language ?? '') ? '* ' : '# ';
    return `${cells.filter(({ source }) => source.trim()).map(({ type, source }) => type === 'code' ? source.trimEnd()
        : source.trimEnd().split('\n').map((line) => (mark + line).trimEnd()).join('\n')).join('\n\n')}\n`;
}

export const scriptEnding = (language: string | undefined): string | undefined => ({ r: 'R', python: 'py', stata: 'do', julia: 'jl' })[language?.toLowerCase() ?? ''];

const escaped = (text: string): string => text.replace(/[&<>"]/g, (sign) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[sign]!);

const STYLE = `
:root {
    color-scheme: light;
    --code-keyword: #83389b; --code-string: #1c7458; --code-number: #ad3f19; --code-comment: #776d80; --code-function: #2b5fa8; --code-type: #b02a5b;
}
body { max-width: 800px; margin: 40px auto; padding: 0 20px; font: 17px/1.6 "Source Sans 3", "Segoe UI", system-ui, sans-serif; color: #241d2d; background: #fff; }
h1, h2, h3, h4 { line-height: 1.2; }
pre { font: 13.5px/1.6 "JetBrains Mono", ui-monospace, Consolas, monospace; font-variant-ligatures: none; margin: 0 0 12px; white-space: pre-wrap; overflow-wrap: anywhere; }
pre.code, pre:has(code) { padding: 14px 18px; border-radius: 14px; background: #faf7f5; }
pre.output { padding: 0 18px; }
pre.error { border-left: 3px solid #c0272d; }
code { font: .85em "JetBrains Mono", ui-monospace, Consolas, monospace; }
img { max-width: 100%; }
iframe { width: 100%; border: 0; display: block; margin-bottom: 12px; }
table { border-collapse: collapse; }
th, td { padding: 6px 18px 6px 0; border-bottom: 1px solid #e8e1dc; text-align: left; }
a { color: #ad3f19; }
blockquote { margin: 12px 0; padding: 12px 18px; border-radius: 10px; background: #f8f5f2; }
.katex-html { display: none; }
@media print { body { margin: 0; max-width: none; } }
`;

/** (in a frame of its own, as on the page: what an output's HTML does stays there) */
const FRAME = '<style>body{margin:0;padding:2px;font:14px system-ui,sans-serif;color:#241d2d}table{border-collapse:collapse;font-size:13px}th,td{padding:4px 10px;text-align:right;border-bottom:1px solid #e8e1dc}</style>';
const TELL = '<script>new ResizeObserver(() => parent.postMessage({ height: Math.ceil(document.documentElement.getBoundingClientRect().height) }, "*")).observe(document.documentElement)</script>';
const LISTEN = `<script>addEventListener('message', ({ source, data }) => {
    for (const frame of document.querySelectorAll('iframe')) if (frame.contentWindow === source && data?.height > 0) frame.style.height = data.height + 'px';
});</script>`;

function outputHtml(output: Output): string {
    if (output.type === 'data') {
        const html = output.data['text/html'];
        if (typeof html === 'string') return `<iframe sandbox="allow-scripts allow-popups" srcdoc="${escaped(`${FRAME}${html}${TELL}`)}"></iframe>`;
        const picture = pictureOf(output);
        if (picture) return `<p><img src="${escaped(picture)}" alt=""></p>`;
        const markdown = output.data['text/markdown'];
        if (typeof markdown === 'string') return renderMarkdown(markdown);
    }
    const text = textOf(output);
    return text.trim() ? `<pre class="output${output.type === 'error' ? ' error' : ''}">${escaped(text.trimEnd())}</pre>` : '';
}

export async function pageOf(title: string, cells: readonly Cell[], language: string | undefined, image: (cell: Cell, source: string) => string): Promise<string> {
    if (cells.some((cell) => cell.type === 'markdown' && hasMath(cell.source))) await loadKatex();
    let colours = '';
    const body = cells.map((cell) => {
        if (cell.type === 'markdown') return renderMarkdown(cell.source, (source) => image(cell, source));
        if (cell.type === 'raw') return `<pre>${escaped(cell.source)}</pre>`;
        const { html, css } = coloredCode(cell.source, language);
        colours = css || colours;
        return [
            cell.source.trim() && !isHidden(cell, 'source') ? `<pre class="code">${html}</pre>` : '',
            ...isHidden(cell, 'outputs') ? [] : cell.outputs.map(outputHtml)
        ].filter(Boolean).join('\n');
    }).join('\n');
    return `<!doctype html>\n<html>\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, initial-scale=1">\n<title>${escaped(title)}</title>\n<style>${STYLE}${colours}</style>\n${LISTEN}\n</head>\n<body>\n${body}\n</body>\n</html>\n`;
}

/** Gives the reader a file. */
export function download(name: string, text: string, type: string): void {
    const link = document.createElement('a');
    link.href = URL.createObjectURL(new Blob([text], { type }));
    link.download = name;
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 60_000);
}
