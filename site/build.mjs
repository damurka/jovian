// The documentation site, https://jovian.damurka.com/: `npm run build:site`, to dist/site.
//
// The pages are the repository's own (pages/, CONTRIBUTING.md and others), placed by nav.mjs, and a reference made from
// lib/ (exports.mjs). Docly renders them, and this writes each to a file. A link that leads nowhere fails the build.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, posix } from 'node:path';
import { createHandler } from '@damurka/docly';
import { exportPages } from './exports.mjs';
import { PAGES, TABS } from './nav.mjs';

const ROOT = join(import.meta.dirname, '..');
const OUT = join(ROOT, 'dist', 'site');
const ORIGIN = 'https://jovian.damurka.com';
const BASE = '';
const REPOSITORY = 'https://github.com/damurka/jovian';

const problems = [];
const text = (file) => readFileSync(join(ROOT, file), 'utf8').replaceAll('\r', '');
/** A page: with the programs that it names in `<!-- code: file -->`, which GitHub has a link to, and no other comments. */
const read = (file) => text(file)
    .replace(/^<!-- code: (.+) -->$/gm, (_, name) => `\`\`\`${name.split('.').at(-1).replace('cjs', 'js')}\n${text(posix.join(posix.dirname(file), name)).trim().replace('../../dist/lib/index.js', '@damurka/jovian')}\n\`\`\``)
    .replace(/^<!--[\s\S]*?-->\n/gm, '')
    .replace(/^:::walkthrough\n[\s\S]*?^:::$/gm, (block) => located(block, file));

/** A walkthrough's steps name the first and the last line they are about, by how these begin: {file: `first` to `last`}. Docly wants numbers. */
function located(block, page) {
    const files = new Map([...block.matchAll(/^@file (.+)\n```\w+\n([\s\S]*?)\n```$/gm)].map(([, name, code]) => [name, code.split('\n')]));
    return block.replace(/^(@step .*)\{([^:]+): `(.+?)` to `(.+?)`\}$/gm, (_, title, name, first, last) => {
        const lines = files.get(name) ?? [];
        const from = lines.findIndex((line) => line.startsWith(first));
        const to = lines.findIndex((line, i) => i >= from && line.startsWith(last));
        if (from < 0 || to < 0) problems.push(`${page}: ${name} has no "${from < 0 ? first : last}" for "${title.trim()}"`);
        return `${title}{${name}:${from + 1}-${to + 1}}`;
    });
}

// ---- The pages ----

const pages = PAGES.map(([route, file, about, label]) => ({ route, file, about, label, source: read(file) }));
pages.splice(pages.findIndex(({ route }) => route.startsWith('reference/themisto')), 0,
    // (their links are from the root)
    ...exportPages(ROOT).map(({ slug, title, names, source }) => ({ route: `reference/every-export/${slug}`, file: 'lib.md', about: names, label: title, source })));
pages.push({ route: 'changelog', file: 'CHANGELOG.md', source: read('CHANGELOG.md') });

for (const name of readdirSync(join(ROOT, 'site', 'pages'), { recursive: true })) {
    const file = posix.join('site/pages', name.replaceAll('\\', '/'));
    if (file.endsWith('.md') && !pages.some((page) => page.file === file)) problems.push(`${file} is not in site/nav.mjs`);
}
const nameOf = ({ label, source }) => (label ?? /^# (.*)$/m.exec(source)[1]).replaceAll('`', '');

// The first page of each tab: its groups, and a card for each page of them
for (const [tab, [title, text]] of Object.entries(TABS)) {
    const own = pages.filter(({ route }) => route.startsWith(`${tab}/`));
    const groups = Map.groupBy(own, ({ route }) => posix.dirname(route));
    const cards = [...groups].map(([folder, list]) => {
        const name = folder === tab ? '' : `## ${folder.split('/').at(-1).replaceAll('-', ' ').replace(/^./, (first) => first.toUpperCase())}\n\n`;
        return `${name}:::cards\n${list.map((page) => `- [${nameOf(page)}](${ORIGIN}${BASE}/${page.route}): ${page.about}`).join('\n')}\n:::`;
    });
    pages.splice(pages.indexOf(own[0]), 0, { route: tab, file: `${tab}.md`, source: `# ${title}\n\n${text}\n\n${cards.join('\n\n')}\n` });
}

// ---- When each page last changed: the day of the last commit to its file ----

const git = (...args) => execFileSync('git', ['-c', 'core.quotepath=off', ...args], { cwd: ROOT, encoding: 'utf8', maxBuffer: 1 << 28 });
const dates = new Map();
// (a checkout with only the last commit would give every file that day, so there it has none)
if (git('rev-parse', '--is-shallow-repository').trim() === 'false') {
    let day;
    for (const line of git('log', '--format=%x00%cs', '--name-only', '--', '*.md').split('\n')) {
        if (line.startsWith('\0')) day = line.slice(1);
        else if (line && !dates.has(line)) dates.set(line, day);
    }
}

// ---- Links: between files, as they work on GitHub too. To a page of the site, or else to the file on GitHub ----

/** What GitHub and Docly make of a heading. */
const anchorOf = (heading) => heading.trim().toLowerCase().replace(/[^\p{L}\p{N}\s_-]/gu, '').replace(/\s/g, '-');
const headings = (source) => [...source.matchAll(/^#+ (.*)$/gm)].map(([, heading]) => anchorOf(heading));

/** Those that pages show, to be copied. */
const pictures = new Set();

function linked({ file, source }) {
    const resolved = (link) => {
        if (/^(https?:|mailto:|#|\/)/.test(link)) return link;
        const [path, anchor] = link.split('#');
        const to = posix.join(posix.dirname(file), path).replace(/\/$/, '');
        if (/\.(png|svg)$/.test(to) && existsSync(join(ROOT, to))) {
            pictures.add(to);
            return `${BASE}/images/${posix.basename(to)}`;
        }
        const page = pages.find((one) => one.file === to);
        if (page) {
            // (a page's title is no place in it)
            const place = anchor && anchor !== headings(page.source)[0] ? `#${anchor}` : '';
            return `${ORIGIN}${BASE}/${page.route === 'index' ? '' : page.route}${place}`;
        }
        if (!existsSync(join(ROOT, to))) {
            problems.push(`${file}: ${link} is not there`);
            return link;
        }
        return `${REPOSITORY}/${statSync(join(ROOT, to)).isDirectory() ? 'tree' : 'blob'}/main/${to}${anchor ? `#${anchor}` : ''}`;
    };
    // Code is left as it is.
    return source.split(/(^```[\s\S]*?^```$)/m).map((part, i) => i % 2 ? part : part
        .replace(/\]\(([^)\s]+)\)/g, (_, link) => `](${resolved(link)})`)
        // (Docly's look for what opens)
        .replace(/^<details>$/gm, '<details class="fold">')
        .replace(/(<a [^>]*href=")([^"]+)"/g, (_, before, link) => `${before}${resolved(link).replace(ORIGIN, '')}"`)).join('');
}

/** For llms.txt, the search and the .md of each page: a question that opens is a heading, so that the search has it by itself. */
const plain = (source) => source.split(/(^```[\s\S]*?^```$)/m).map((part, i) => i % 2 ? part : part
    .replace(/^<summary>(.*)<\/summary>$/gm, (_, text) => `\n### ${text.replace(/<\/?code>/g, '`').replaceAll('&lt;', '<').replaceAll('&amp;', '&')}`)
    .replace(/^> \[!(\w)(\w+)\]$/gm, (_, first, rest) => `> **${first}${rest.toLowerCase()}**`)).join('');

// The look: assets/ and the fonts, named with a hash so that a browser takes a new one at once
const FONTS = { bricolage: 'bricolage-grotesque/files/bricolage-grotesque-latin-wght-normal', source: 'source-sans-3/files/source-sans-3-latin-wght-normal', 'source-italic': 'source-sans-3/files/source-sans-3-latin-wght-italic', jetbrains: 'jetbrains-mono/files/jetbrains-mono-latin-wght-normal' };
const hashOf = (asset) => createHash('sha256').update(readFileSync(join(import.meta.dirname, 'assets', asset))).digest('hex').slice(0, 12);
const themeUrl = `${BASE}/theme.css?v=${hashOf('theme.css')}`;

const handlerOf = (textOf) => createHandler({
    spec: false, title: 'Jovian', siteUrl: ORIGIN, basePath: BASE, guidesRoute: '',
    guides: pages.filter(({ route }) => route !== 'changelog').map((page, i) => ({
        path: page.route in TABS ? `${page.route}/index.md` : `${page.route}.md`,
        source: `---\norder: ${i + 1}\n${page.label ? `sidebar_label: ${JSON.stringify(page.label)}\n` : ''}${dates.has(page.file) ? `updated: ${dates.get(page.file)}\n` : ''}---\n\n${textOf(linked(page))}`
    })),
    // (it has its own title)
    changelog: { source: linked(pages.at(-1)).replace(/^# .*\n/, '') },
    logoUrl: `${BASE}/icon.svg`,
    // Only a page of this repository has HTML in it
    allowHtml: true,
    // (Docly's own text names an API's endpoints)
    strings: { en: { searchPlaceholder: 'Search the documentation' } },
    headScripts: `<link rel="stylesheet" href="${themeUrl}">`,
    // (from here, not from elsewhere)
    mermaidUrl: `${BASE}/mermaid.min.js`,
    headerLinks: [{ text: 'Jovian on npm', url: 'https://www.npmjs.com/package/@damurka/jovian', icon: 'npm' }, { text: 'Jovian on GitHub', url: REPOSITORY, icon: 'github' }]
});

// ---- To files ----

const [handler, plainHandler] = [handlerOf((source) => source), handlerOf(plain)];

async function get(path, status = 200) {
    const response = await (/\.(md|txt|json)$/.test(path) ? plainHandler : handler)(new Request(`${ORIGIN}${BASE}/${path}`, { headers: { accept: 'text/html' } }));
    if (response.status !== status) throw new Error(`/${path}: ${response.status}`);
    return Buffer.from(await response.arrayBuffer());
}
function write(file, body) {
    mkdirSync(dirname(join(OUT, file)), { recursive: true });
    writeFileSync(join(OUT, file), body);
}

/** With the box that finds a problem, on the page of them. */
const finished = (body, route) => body.replace(/(?=<\/body>)/, route === 'get-started/troubleshooting' ? `<script src="${BASE}/find.js?v=${hashOf('find.js')}"></script>` : '');

rmSync(OUT, { recursive: true, force: true });
const html = new Map();
const assets = new Set();
for (const { route } of pages) {
    const body = finished((await get(route === 'index' ? '' : route)).toString(), route);
    html.set(route === 'index' ? '' : route, body);
    // GitHub Pages shows a/index.html for /a, and it is not said which it takes of that folder and an a.html
    write(route in TABS ? `${route}/index.html` : `${route}.html`, body);
    write(`${route}.md`, await get(`${route}.md`));
    for (const [, asset] of body.matchAll(/\/_assets\/([\w.-]+)/g)) assets.add(asset);
}
for (const file of ['search.json', 'llms.txt', 'llms-full.txt', 'sitemap.xml', 'robots.txt', '_spec/docs.json', ...[...assets].map((name) => `_assets/${name}`)]) {
    write(file, await get(file));
}
const icon = readFileSync(join(import.meta.dirname, 'icon.svg'));
write('icon.svg', icon);
write('404.html', await get('there-is-no-such-page', 404));
for (const picture of pictures) write(`images/${posix.basename(picture)}`, readFileSync(join(ROOT, picture)));
write('.nojekyll', '');
for (const [name, file] of [['mermaid.min.js', 'dist/mermaid.min.js'], ['mermaid-LICENSE.txt', 'LICENSE']]) write(name, readFileSync(join(import.meta.dirname, 'node_modules', 'mermaid', file)));
cpSync(join(import.meta.dirname, 'assets'), OUT, { recursive: true });
for (const [name, file] of Object.entries(FONTS)) write(`fonts/${name}.woff2`, readFileSync(join(import.meta.dirname, 'node_modules', '@fontsource-variable', `${file}.woff2`)));
// (the fonts' licence asks to go with them)
for (const name of ['bricolage-grotesque', 'source-sans-3', 'jetbrains-mono']) write(`fonts/${name}-LICENSE.txt`, readFileSync(join(import.meta.dirname, 'node_modules', '@fontsource-variable', name, 'LICENSE')));

// ---- Every link of every page, as the browser will have it ----

const places = new Map([...html].map(([route, body]) => [route, new Set([...body.matchAll(/ id="([^"]+)"/g)].map(([, id]) => id))]));
let links = 0;
for (const [route, body] of html) {
    for (const [, address] of body.matchAll(/<a [^>]*href="([^"]*)"[^>]*>\s*<\/a>/g)) problems.push(`/${route}: the link to ${address} has no text`);
    for (const [, , address] of body.replace(/<script[\s\S]*?<\/script>/g, '').matchAll(/ (href|src)="([^"]*)"/g)) {
        const url = new URL(address.replaceAll('&amp;', '&'), `${ORIGIN}${BASE}/${route}`);
        if (url.origin !== ORIGIN) continue;
        links++;
        const to = decodeURIComponent(url.pathname).slice(BASE.length + 1);
        const place = decodeURIComponent(url.hash.slice(1));
        if (!url.pathname.startsWith(BASE) || !(places.has(to) || existsSync(join(OUT, to)))) problems.push(`/${route}: ${address} leads nowhere`);
        else if (place && places.has(to) && !places.get(to).has(place)) problems.push(`/${route}: ${address}: no such place on that page`);
    }
}

// ---- And every link to the site in the rest of the repository ----

const elsewhere = execFileSync('git', ['grep', '-IoE', `${ORIGIN}[-/A-Za-z0-9_.#]*`, '--', '.', ':!site'], { cwd: ROOT, encoding: 'utf8' });
for (const line of elsewhere.trim().split('\n')) {
    const at = line.indexOf(':');
    const [file, address] = [line.slice(0, at), line.slice(at + 1).replace(/\.$/, '')];
    const { pathname, hash } = new URL(address);
    const to = pathname.slice(1);
    links++;
    if (!places.has(to)) problems.push(`${file}: ${address} leads nowhere`);
    else if (hash && !places.get(to).has(hash.slice(1))) problems.push(`${file}: ${address}: no such place on that page`);
}

if (problems.length) {
    console.error(`${problems.length} problem(s):\n${[...new Set(problems)].map((one) => `  ${one}`).join('\n')}`);
    process.exit(1);
}
console.log(`${pages.length} pages, ${links} links checked: dist/site`);
