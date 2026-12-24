// dist/site at http://127.0.0.1:4180/jovian/, served as GitHub Pages does: /a is a.html, and 404.html for the rest.
import { createServer } from 'node:http';
import { readFileSync, statSync } from 'node:fs';
import { extname, join, sep } from 'node:path';

const SITE = join(import.meta.dirname, '..', 'dist', 'site');
const PORT = Number(process.env.PORT ?? 4180);
const TYPES = { html: 'text/html', css: 'text/css', js: 'text/javascript', json: 'application/json', svg: 'image/svg+xml', xml: 'application/xml', md: 'text/markdown', txt: 'text/plain' };

createServer((request, response) => {
    const path = decodeURIComponent(new URL(request.url, 'http://site').pathname);
    if (path === '/' || path === '/jovian') return response.writeHead(302, { location: '/jovian/' }).end();
    const wanted = join(SITE, path.startsWith('/jovian/') ? path.slice('/jovian/'.length) : '404.html');
    const file = !wanted.startsWith(SITE + sep) && wanted !== SITE ? undefined
        : [wanted, `${wanted}.html`, join(wanted, 'index.html')].find((one) => statSync(one, { throwIfNoEntry: false })?.isFile());
    const type = TYPES[extname(file ?? '404.html').slice(1)] ?? 'application/octet-stream';
    response.writeHead(file ? 200 : 404, { 'content-type': `${type}; charset=utf-8`, 'cache-control': 'no-store' }).end(readFileSync(file ?? join(SITE, '404.html')));
}).listen(PORT, '127.0.0.1', () => console.log(`http://127.0.0.1:${PORT}/jovian/`));
