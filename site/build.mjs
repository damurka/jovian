// The documentation site, https://jovian.damurka.com/: `npm run build:site`, to dist/site.
//
// The pages are the repository's own (pages/, CONTRIBUTING.md and others), placed by nav.mjs, and a reference made from
// lib/ (exports.mjs). Docly renders them, and this writes each to a file. A link that leads nowhere fails the build.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { dirname, join, posix } from 'node:path';
import { createHandler } from './docly.mjs';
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
    .replace(/^<!-- code: (.+) -->$/gm, (_, name) => `\`\`\`${name.split('.').at(-1)}\n${text(posix.join(posix.dirname(file), name)).trim().replace('../../dist/lib/index.js', '@damurka/jovian')}\n\`\`\``)
    .replace(/^<!--[\s\S]*?-->\n/gm, '');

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
const escaped = (text) => text.replaceAll('&', '&amp;').replaceAll('<', '&lt;');

// The first page of each tab: its groups, and a card for each page of them
for (const [tab, [title, text]] of Object.entries(TABS)) {
    const own = pages.filter(({ route }) => route.startsWith(`${tab}/`));
    const groups = Map.groupBy(own, ({ route }) => posix.dirname(route));
    const cards = [...groups].map(([folder, list]) => {
        const name = folder === tab ? '' : `## ${folder.split('/').at(-1).replaceAll('-', ' ').replace(/^./, (first) => first.toUpperCase())}\n\n`;
        return `${name}<div class="cards">\n${list.map((page) => `<a href="${BASE}/${page.route}"><b>${escaped(nameOf(page))}</b> ${escaped(page.about)}</a>`).join('\n')}\n</div>`;
    });
    pages.splice(pages.indexOf(own[0]), 0, { route: tab, file: `${tab}.md`, source: `# ${title}\n\n${text}\n\n${cards.join('\n\n')}\n` });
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
    // Code is left as it is. (Docly shows the marks of code in a title)
    return source.replace(/^# .*$/m, (title) => title.replaceAll('`', '')).split(/(^```[\s\S]*?^```$)/m).map((part, i) => i % 2 ? part : part
        // Docly 0.3.0 leaves out the code in the text of a link: there it is plain text
        .replace(/\[([^\][]*`[^\][]*)\](?=\()/g, (_, text) => `[${text.replaceAll('`', '')}]`)
        .replace(/\]\(([^)\s]+)\)/g, (_, link) => `](${resolved(link)})`)
        .replace(/(<a [^>]*href=")([^"]+)"/g, (_, before, link) => `${before}${resolved(link).replace(ORIGIN, '')}"`)).join('');
}

/** GitHub's `> [!TIP]`, as Docly's box. */
const callouts = (source) => source.replace(/^> \[!(\w+)\]\n((?:>.*(?:\n|$))+)/gm, (_, kind, text) => `<div class="callout callout-${kind.toLowerCase()}">\n\n${text.replace(/^> ?/gm, '')}\n</div>\n`);

/** The HTML of a page as Markdown, for llms.txt, the search and the .md of each page. */
const plain = (source) => source.split(/(^```[\s\S]*?^```$)/m).map((part, i) => i % 2 ? part : part
    .replace(/^<h1>.*<\/h1>$/gm, '').replace(/<figure><pre>(.*?)<\/pre><\/figure>/g, '`$1`').replace(/<img [^>]*alt="([^"]*)"[^>]*>/g, '$1')
    .replace(/^<a [^>]*href="([^"]+)"[^>]*><b>(.*?)<\/b> ?(.*)<\/a>$/gm, (_, link, name, text) => `- [${name}](${link.startsWith('/') ? ORIGIN : ''}${link}): ${text}`)
    .replace(/<a [^>]*href="([^"]+)"[^>]*>(.*?)<\/a>/g, (_, link, text) => `[${text}](${link.startsWith('/') ? ORIGIN : ''}${link})`)
    .replace(/^<summary>(.*)<\/summary>$/gm, (_, text) => `### ${text.replace(/<\/?code>/g, '`')}`).replace(/^<\/?details>$/gm, '').replace(/^> \[!(\w)(\w+)\]$/gm, (_, first, rest) => `> **${first}${rest.toLowerCase()}**`)
    .replace(/<b>(.*?)<\/b>/g, '**$1.**').replace(/<code>(.*?)<\/code>/g, '`$1`').replace(/^<\/?(div|p|figure)[^>]*>/gm, '').replace(/<\/(p|figure)>$/gm, '')
    .replaceAll('&lt;', '<').replaceAll('&amp;', '&')).join('').replace(/\n{3,}/g, '\n\n');

// The look: assets/ and the fonts, named with a hash so that a browser takes a new one at once
const FONTS = { bricolage: 'bricolage-grotesque/files/bricolage-grotesque-latin-wght-normal', source: 'source-sans-3/files/source-sans-3-latin-wght-normal', 'source-italic': 'source-sans-3/files/source-sans-3-latin-wght-italic', jetbrains: 'jetbrains-mono/files/jetbrains-mono-latin-wght-normal' };
const hashOf = (asset) => createHash('sha256').update(readFileSync(join(import.meta.dirname, 'assets', asset))).digest('hex').slice(0, 12);
const themeUrl = `${BASE}/theme.css?v=${hashOf('theme.css')}`;

const handlerOf = (textOf) => createHandler({
    spec: false, title: 'Jovian', siteUrl: ORIGIN, basePath: BASE, guidesRoute: '',
    guides: pages.filter(({ route }) => route !== 'changelog').map((page, i) => ({
        path: page.route in TABS ? `${page.route}/index.md` : `${page.route}.md`,
        source: `---\norder: ${i + 1}\n${page.label ? `sidebar_label: ${JSON.stringify(page.label)}\n` : ''}---\n\n${textOf(linked(page))}`
    })),
    // (it has its own title)
    changelog: { source: linked(pages.at(-1)).replace(/^# .*\n/, '') },
    logoUrl: `${BASE}/icon.svg`,
    // Only a page of this repository has HTML in it
    allowHtml: true,
    // (0.3.0 leaves out what `headScripts` gives it)
    customCss: `@import url("${themeUrl}");`,
    // (Docly's menu for an API that there is none of here)
    strings: { en: { menuApi: 'More' } },
    // (from here, not from elsewhere)
    mermaidUrl: `${BASE}/mermaid.min.js`,
    headerLinks: [{ text: 'npm', url: 'https://www.npmjs.com/package/@damurka/jovian' }, { text: 'GitHub', url: REPOSITORY }]
});

// ---- To files ----

const [handler, plainHandler] = [handlerOf(callouts), handlerOf(plain)];

async function get(path, status = 200) {
    const response = await (/\.(md|txt|json)$/.test(path) ? plainHandler : handler)(new Request(`${ORIGIN}${BASE}/${path}`, { headers: { accept: 'text/html' } }));
    if (response.status !== status) throw new Error(`/${path}: ${response.status}`);
    return Buffer.from(await response.arrayBuffer());
}
function write(file, body) {
    mkdirSync(dirname(join(OUT, file)), { recursive: true });
    writeFileSync(join(OUT, file), body);
}

// The header's links, which Docly has only words for
const ICONS = {
    npm: 'M0 0v16h16V0H0zm13 13h-2V5H8v8H3V3h10v10z',
    GitHub: 'M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82a7.7 7.7 0 0 1 4 0c1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.01 8.01 0 0 0 16 8c0-4.42-3.58-8-8-8z'
};
const withIcons = (body) => body.replace(/(<a class="header-link"[^>]*)>(npm|GitHub)<\/a>/g, (_, link, name) => `${link} aria-label="Jovian on ${name}" title="${name}"><svg viewBox="0 0 16 16" aria-hidden="true"><path fill="currentColor" d="${ICONS[name]}"/></svg></a>`);

/** On a phone the switch of the theme is in the menu, where there is room for it. */
const THEME_ITEM = '<button class="menu-item theme-item" data-action="theme"><span class="to-dark">Dark mode</span><span class="to-light">Light mode</span></button>';
const withTheme = (body) => body.replace(/(<div class="menu-pop">)(?=<a [^>]*href="[^"]*\/changelog")/, `$1${THEME_ITEM}`);

/** Where Docly has no sidebar (the home page, 404), a narrow window has the changelog's: every page of the site. */
const everyPage = /<nav class="sidebar"[\s\S]*?<\/nav>/.exec((await get('changelog')).toString())[0]
    .replace('class="sidebar"', 'class="sidebar narrow-only"').replace(/<div class="nav-section static"><div class="nav-heading">Overview<[\s\S]*?<\/ul><\/div>/, '')
    // (without its own mark, and the group of the changelog and an API that there is none of here)
    .replace(/(<div class="nav-section static">(?:(?!<div class="nav-section)[\s\S])*)(?=<\/nav>$)/, '').replace(/class="nav-link active"/g, 'class="nav-link"');
const withSidebar = (body) => body.includes('<nav class="sidebar') ? body : body.replace(/(?=<main )/, () => everyPage);

const credited = (body, route) => withSidebar(withTheme(withIcons(body))).replace(/<li><a [^>]*><span class="label">API reference<\/span><\/a><\/li>/, '').replace(/<\/main>/, '<footer class="credit">Made with <a href="https://github.com/damurka/docly-js">Docly</a></footer></main>')
    .replace(/<\/body>/, (end) => `${['menu.js', ...route === 'get-started/troubleshooting' ? ['find.js'] : []].map((name) => `<script src="${BASE}/${name}?v=${hashOf(name)}"></script>`).join('')}${end}`);

rmSync(OUT, { recursive: true, force: true });
const html = new Map();
const assets = new Set();
const inOrder = pages.filter(({ route }) => route !== 'index' && route !== 'changelog' && !(route in TABS));
for (const { route } of pages) {
    const at = inOrder.findIndex((page) => page.route === route);
    const onward = [['Before this', inOrder[at - 1]], ['Next', inOrder[at + 1]]].filter(([, page]) => at >= 0 && page)
        .map(([word, page]) => `<a href="${BASE}/${page.route}"><small>${word}</small>${escaped(nameOf(page))}</a>`);
    // Docly writes the names of the groups With Capitals
    const sentence = (name) => name[0] + name.slice(1).toLowerCase().replace('themisto', 'Themisto');
    // In place of Docly's foot of the page: links to the changelog and llms.txt, which its menu has too
    const body = credited((await get(route === 'index' ? '' : route)).toString(), route)
        .replace(/<footer class="page-footer">[\s\S]*?<\/footer>/, onward.length ? `<nav class="onward" aria-label="Next pages">${onward.join('')}</nav>` : '')
        .replace(/(<div class="nav-heading">)([^<]+)/g, (_, tag, name) => tag + sentence(name))
        .replace(/(<nav class="breadcrumbs"[\s\S]*?<\/span>)([^<]+)(<\/nav>)/, (_, tag, name, end) => tag + sentence(name) + end);
    html.set(route === 'index' ? '' : route, body);
    // GitHub Pages shows a/index.html for /a, and it is not said which it takes of that folder and an a.html
    write(route in TABS ? `${route}/index.html` : `${route}.html`, body);
    write(`${route}.md`, await get(`${route}.md`));
    for (const [, asset] of body.matchAll(/\/_assets\/([\w.-]+)/g)) assets.add(asset);
}
for (const file of ['search.json', 'llms.txt', 'llms-full.txt', 'sitemap.xml', '_spec/docs.json', ...[...assets].map((name) => `_assets/${name}`)]) {
    write(file, await get(file));
}
const icon = readFileSync(join(import.meta.dirname, 'icon.svg'));
write('icon.svg', icon);
write('_assets/favicon.svg', icon);
write('404.html', credited((await get('there-is-no-such-page', 404)).toString()));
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
