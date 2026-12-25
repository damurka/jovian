// Runs three pieces of R and writes what came of them to report.html: text, a plot and an error.
import { writeFileSync } from 'node:fs';
import { SessionManager } from '../../dist/lib/index.js';

const escaped = (text) => text.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('"', '&quot;');
const withoutColours = (text) => text.replace(/\x1b\[[0-9;]*m/g, '');

/** One message of `result.output` as HTML, in the best form it has. */
function toHtml({ msgType, content }) {
    if (msgType === 'stream') return `<pre class="${content.name}">${escaped(content.text)}</pre>`;
    if (msgType === 'error') return `<pre class="error">${escaped(withoutColours(content.traceback.join('\n')))}</pre>`;
    if (!content.data) return '';

    const { 'text/html': html, 'image/svg+xml': svg, 'image/png': png, 'text/plain': text } = content.data;
    // HTML from code can hold scripts. In a sandboxed frame they can't reach your page
    if (html) return `<iframe sandbox="allow-scripts" srcdoc="${escaped(html)}"></iframe>`;
    if (svg) return `<img src="data:image/svg+xml,${encodeURIComponent(svg)}" alt="Plot">`;
    if (png) return `<img src="data:image/png;base64,${png}" width="${content.metadata['image/png']?.width ?? ''}" alt="Plot">`;
    return `<pre>${escaped(text ?? '')}</pre>`;
}

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

let page = '<!doctype html><meta charset="utf-8"><title>Report</title><style>.error { color: #b02a5b }</style>';
for (const code of ['summary(cars)', 'plot(cars, pch = 19)', 'log("a")']) {
    const { output } = await session.execute(code);
    page += `<h2><code>${escaped(code)}</code></h2>${output.map(toHtml).join('')}`;
}
writeFileSync('report.html', page);
console.log('Wrote report.html');

await manager.stopAll();
