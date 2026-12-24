// dist/site at http://127.0.0.1:4180/, served as GitHub Pages does: /a is a.html, and 404.html for the rest.
import { createServer } from 'node:http';
import { readFileSync, statSync } from 'node:fs';
import { extname, join, sep } from 'node:path';

const SITE = join(import.meta.dirname, '..', 'dist', 'site');
const PORT = Number(process.env.PORT ?? 4180);
const TYPES = { html: 'text/html', css: 'text/css', js: 'text/javascript', json: 'application/json', svg: 'image/svg+xml', xml: 'application/xml', md: 'text/markdown', txt: 'text/plain' };

/** Links in the text have the site's address in them: here they stay here. */
const here = (html) => html.toString().replaceAll('href="https://jovian.damurka.com/', 'href="/');

createServer((request, response) => {
    const path = decodeURIComponent(new URL(request.url, 'http://site').pathname);
    const wanted = join(SITE, path.slice(1));
    const file = !wanted.startsWith(SITE + sep) && wanted !== SITE ? undefined
        : [wanted, `${wanted}.html`, join(wanted, 'index.html')].find((one) => statSync(one, { throwIfNoEntry: false })?.isFile());
    const type = TYPES[extname(file ?? '404.html').slice(1)] ?? 'application/octet-stream';
    const body = readFileSync(file ?? join(SITE, '404.html'));
    response.writeHead(file ? 200 : 404, { 'content-type': `${type}; charset=utf-8`, 'cache-control': 'no-store' }).end(type === 'text/html' ? here(body) : body);
}).listen(PORT, '127.0.0.1', () => console.log(`http://127.0.0.1:${PORT}/`));
