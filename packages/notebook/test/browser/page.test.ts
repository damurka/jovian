// The built page in a real browser, against Themisto and, when JOVIAN_TEST_JUPYTER_URL names one, a Jupyter Server
// (its token in JOVIAN_TEST_JUPYTER_TOKEN; the page at static/index.html, as one of its extra static files).
//
// The browser is the Chrome or Edge that is installed: none is downloaded. JOVIAN_TEST_BROWSER picks one ("msedge").
// Notebooks are made through the server's own API, so the server may be on another machine.
import { after, before, describe, test } from 'node:test';
import * as assert from 'node:assert';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { type Browser, type BrowserContext, chromium, type Locator, type Page } from 'playwright-core';
import { canRun, temporaryFolder, Themisto, TOKEN } from '../../../../test/integration/themisto.ts';

const BUILT = join(import.meta.dirname, '../../../../dist/notebook');
const WAIT = 30_000;
/** To the end of a text. */
const END = process.platform === 'darwin' ? 'Meta+ArrowDown' : 'Control+End';
const UNDO = process.platform === 'darwin' ? 'Meta+z' : 'Control+z';

interface Server {
    url: string;
    token: string;
    /** Of the page, under the url. */
    page: string;
    stop(): Promise<unknown> | void;
}

const { JOVIAN_TEST_JUPYTER_URL: jupyterUrl, JOVIAN_TEST_JUPYTER_TOKEN: jupyterToken = '', CI } = process.env;
const servers: { name: string; skip: string | false; r: boolean; start(): Promise<Server> }[] = [{
    name: 'Themisto', r: true,
    skip: !existsSync(join(BUILT, 'index.html')) ? 'the page is not built' : !canRun && 'themisto, elara or R is missing',
    start: async () => {
        const themisto = await Themisto.start(['--notebook', BUILT, '--root-dir', temporaryFolder()]);
        return { url: themisto.http, token: TOKEN, page: '/notebook/', stop: () => themisto.stop() };
    }
}, {
    name: 'a Jupyter Server', r: false, skip: !jupyterUrl && 'JOVIAN_TEST_JUPYTER_URL is not set',
    start: () => Promise.resolve({ url: jupyterUrl!, token: jupyterToken, page: '/static/index.html', stop: () => undefined })
}];

async function launch(): Promise<Browser> {
    const channels = process.env.JOVIAN_TEST_BROWSER ? [process.env.JOVIAN_TEST_BROWSER] : ['chrome', 'msedge'];
    const errors: string[] = [];
    for (const channel of channels) {
        try {
            return await chromium.launch({ channel });
        } catch (error) {
            errors.push(String(error).split('\n')[0]!);
        }
    }
    throw new Error(`no browser: ${errors.join('; ')}`);
}

const browser = await launch().catch((error: Error) => error);
if (browser instanceof Error && CI) throw browser;
after(() => browser instanceof Error ? undefined : browser.close());

type Json = Record<string, any>;
const code = (source: string): Json => ({ cell_type: 'code', metadata: {}, source, outputs: [], execution_count: null });

for (const { name, skip, r, start } of servers) {
    describe(`the page on ${name}`, { skip: browser instanceof Error ? browser.message : skip, timeout: 240_000 }, () => {
        let server: Server;
        let context: BrowserContext;
        /** What browsers complained about; each test says what it expects. */
        let complaints: string[] = [];
        const made: string[] = [];

        const api = async (method: string, path: string, body?: unknown): Promise<Json> => {
            const response = await fetch(`${server.url}/api/${path}`, { method, headers: { authorization: `token ${server.token}` }, body: body === undefined ? undefined : JSON.stringify(body) });
            const text = await response.text();
            assert.ok(response.ok, `${method} ${path}: ${response.status} ${text}`);
            return text ? JSON.parse(text) as Json : {};
        };
        const read = async (path: string): Promise<Json> => (await api('GET', `contents/${path}`)).content as Json;
        const write = (path: string, content: Json): Promise<Json> => api('PUT', `contents/${path}`, { type: 'notebook', format: 'json', content });

        /** A notebook of its own for each test, open in a new tab. */
        async function open(cells: Json[], language = 'python', extra: Json = {}): Promise<{ page: Page; path: string; cell: (i: number) => Locator; status: Locator }> {
            const path = `test-${Math.random().toString(36).slice(2, 10)}.ipynb`;
            made.push(path);
            await write(path, { nbformat: 4, nbformat_minor: 4, metadata: { kernelspec: { name: 'none', display_name: 'None', language }, ...extra }, cells });
            const page = await context.newPage();
            page.setDefaultTimeout(WAIT);
            page.on('console', (message) => message.type() === 'error' && complaints.push(message.text()));
            page.on('pageerror', (error) => complaints.push(String(error)));
            page.on('dialog', (dialog) => void dialog.accept());
            await page.goto(`${server.url}${server.page}#/${path}`);
            await page.locator('header').waitFor();
            return { page, path, cell: (i) => page.locator('.cell').nth(i), status: page.locator('header .status') };
        }
        const shows = async (where: Locator, text: string | RegExp): Promise<void> => {
            await where.filter({ hasText: text }).first().waitFor({ timeout: WAIT }).catch(async () => {
                assert.fail(`waited for ${text}, there is: ${(await where.allInnerTexts()).join(' | ').slice(0, 500)}`);
            });
        };
        const choose = async (page: Page, menu: string, what: string): Promise<void> => {
            await page.getByRole('navigation', { name: 'Menus' }).getByRole('button', { name: menu, exact: true }).click();
            await page.locator('.menu').getByText(what, { exact: true }).click();
        };
        const ready = (status: Locator): Promise<void> => status.and(status.page().locator('.idle')).waitFor();
        const saved = (page: Page): Promise<void> => page.locator('header [role=status]', { hasText: /^Saved$/ }).waitFor({ timeout: 5000 }).catch(async () => {
            assert.fail(`not saved: ${(await page.locator('header, [role=alert]').allInnerTexts()).join(' | ')} ${complaints.join('; ')}`);
        });

        before(async () => {
            server = await start();
            context = await (browser as Browser).newContext({ colorScheme: 'light' });
            const page = await context.newPage();
            await page.goto(`${server.url}/login?next=${encodeURIComponent(server.page)}`);
            await page.locator('input[type=password]').first().fill(server.token);
            await page.keyboard.press('Enter');
            await page.locator('.home').waitFor({ timeout: WAIT });
            await page.close();
        });
        after(async () => {
            for (const session of await api('GET', 'sessions') as unknown as { id: string; path: string }[]) {
                if (made.includes(session.path)) await api('DELETE', `sessions/${session.id}`);
            }
            for (const path of made) await api('DELETE', `contents/${path}`).catch(() => undefined);
            await context.close();
            await server.stop();
        });
        const quiet = (): void => {
            const all = complaints;
            complaints = [];
            assert.deepStrictEqual(all, []);
        };

        /** The start page, in a folder of its own for each test. */
        async function startPage(): Promise<{
            page: Page; folder: string; row: (name: string) => Locator; choose: (name: string, what: string) => Promise<void>; answer: (action: string, value?: string) => Promise<void>;
        }> {
            const folder = `folder-${Math.random().toString(36).slice(2, 10)}`;
            await api('PUT', `contents/${folder}`, { type: 'directory' });
            const page = await context.newPage();
            page.setDefaultTimeout(WAIT);
            page.on('console', (message) => message.type() === 'error' && complaints.push(message.text()));
            page.on('pageerror', (error) => complaints.push(String(error)));
            await page.goto(`${server.url}${server.page}#/${folder}/`);
            await page.locator('.nothing').waitFor();
            const row = (name: string): Locator => page.locator('.list tbody tr').filter({ has: page.getByRole('link', { name, exact: true }) });
            return {
                page, folder, row,
                choose: async (name, what) => {
                    await row(name).getByRole('button', { name: `More for ${name}` }).click();
                    await page.locator('.menu').getByText(what, { exact: true }).click();
                },
                answer: async (action, value) => {
                    const dialog = page.getByRole('dialog');
                    if (value !== undefined) await dialog.getByRole('textbox').fill(value);
                    await dialog.getByRole('button', { name: action, exact: true }).click();
                }
            };
        }
        /** The folder and what is in it: the server deletes only an empty one. */
        async function clear(folder: string): Promise<void> {
            for (const { path, type } of (await api('GET', `contents/${encodeURI(folder)}`)).content as { path: string; type: string }[]) {
                if (type === 'directory') await clear(path);
                else await api('DELETE', `contents/${path.split('/').map(encodeURIComponent).join('/')}`);
            }
            await api('DELETE', `contents/${encodeURI(folder)}`);
        }

        test('the start page: a new notebook for a kernel, running, and shut down', async () => {
            const { page, folder, answer } = await startPage();
            await page.locator('.card').filter({ hasText: /python/i }).first().click();
            await page.locator('.add').getByRole('button', { name: 'Add code' }).waitFor();
            if (!await page.locator('.cell').count()) await page.locator('.add').getByRole('button', { name: 'Add code' }).click();
            await page.locator('.cell .cm-content').first().click();
            await page.keyboard.type('x = 6 * 7; x');
            await page.keyboard.press('Control+Enter');
            await shows(page.locator('.cell').first().locator('.outputs'), '42');
            await page.keyboard.press('Control+s');
            await saved(page);
            const { metadata } = await read(`${folder}/Untitled.ipynb`);
            assert.strictEqual(metadata.kernelspec.language.toLowerCase(), 'python');

            await page.locator('a.brand').click();
            const running = page.getByRole('region', { name: 'Still running' }).getByRole('listitem').filter({ has: page.getByTitle(`${folder}/Untitled.ipynb`) });
            await running.waitFor();
            await shows(page.locator('.list tr'), /Untitled.ipynb.*Running/s);
            await running.getByRole('button', { name: 'Shut down Untitled.ipynb' }).click();
            await answer('Shut down');
            await running.waitFor({ state: 'detached' });
            assert.ok(!((await api('GET', 'sessions')) as unknown as { path: string }[]).some(({ path }) => path.startsWith(folder)));
            await page.getByRole('region', { name: 'Recent' }).getByRole('link', { name: 'Untitled.ipynb' }).first().waitFor();
            await page.close();
            await clear(folder);
            quiet();
        });

        test('files: made, uploaded, copied, moved, found and deleted', async () => {
            const { page, folder, row, choose, answer } = await startPage();
            await page.getByRole('button', { name: 'New folder' }).click();
            await answer('Create', 'my data');
            await row('my data').waitFor();

            // In pieces, and byte for byte
            const large = Buffer.from(new Uint8Array(13_000_001).map((_, i) => (i * 31 + (i >> 9)) & 255));
            const odd = 'a #1 é.csv';
            await page.getByLabel('Files to upload').setInputFiles([
                { name: 'large.bin', mimeType: '', buffer: large }, { name: odd, mimeType: '', buffer: Buffer.from('x,y\n1,2\n') }, { name: 'empty.txt', mimeType: '', buffer: Buffer.alloc(0) }
            ]);
            for (const name of ['large.bin', odd, 'empty.txt']) await row(name).waitFor();
            const back = await fetch(`${server.url}/files/${folder}/large.bin`, { headers: { authorization: `token ${server.token}` } });
            assert.ok(Buffer.from(await back.arrayBuffer()).equals(large), 'what comes back is what was sent');
            await shows(row('large.bin'), '13 MB');

            // Again: only when that is wanted
            await page.getByLabel('Files to upload').setInputFiles([{ name: odd, mimeType: '', buffer: Buffer.from('other') }]);
            await answer('Cancel');
            assert.strictEqual(await read(`${folder}/${encodeURIComponent(odd)}`), 'x,y\n1,2\n');

            await choose(odd, 'Duplicate');
            const copy = r ? 'a #1 é-Copy.csv' : 'a #1 é-Copy1.csv';
            await row(copy).waitFor();
            await choose(odd, 'Rename or move');
            await answer('Rename', `${folder}/my data/b.csv`);
            await row(odd).waitFor({ state: 'detached' });

            await page.getByRole('searchbox').fill('LARGE');
            await row('empty.txt').waitFor({ state: 'detached' });
            await page.getByRole('searchbox').fill('');
            const down = page.waitForEvent('download');
            await choose(copy, 'Download');
            assert.strictEqual((await down).suggestedFilename(), copy);

            await choose('empty.txt', 'Delete');
            await answer('Cancel');
            await row('empty.txt').waitFor();
            await choose('empty.txt', 'Delete');
            await answer('Delete');
            await row('empty.txt').waitFor({ state: 'detached' });

            await row('my data').getByRole('link').click();
            await row('b.csv').waitFor();
            await page.getByRole('navigation', { name: 'Folder' }).getByRole('link', { name: folder }).click();
            await row('my data').waitFor();
            quiet();
            await page.close();
            await clear(folder);
        });

        test('a text file is edited, with its line endings kept; what is no text is not shown', async () => {
            const { page, folder, row } = await startPage();
            const put = (name: string, format: string, content: string): Promise<Json> => api('PUT', `contents/${folder}/${name}`, { type: 'file', format, content });
            await put('a.R', 'text', 'x <- 1\r\ny <- 2\r\n');
            await put('b.dat', 'base64', Buffer.from([0, 255, 254, 1]).toString('base64'));
            await page.reload();
            await row('a.R').getByRole('link').click();
            await page.locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.type('z <- 3');
            await shows(page.locator('header [role=status]'), 'Not saved');
            await page.keyboard.press('Control+s');
            await saved(page);
            assert.strictEqual(await read(`${folder}/a.R`), 'x <- 1\r\ny <- 2\r\nz <- 3');
            await put('a.R', 'text', 'theirs');
            await page.keyboard.type('!');
            await page.keyboard.press('Control+s');
            await shows(page.getByRole('alert'), 'changed elsewhere');
            assert.strictEqual(await read(`${folder}/a.R`), 'theirs');
            await page.getByRole('button', { name: 'Replace it with mine' }).click();
            await saved(page);
            assert.strictEqual(await read(`${folder}/a.R`), 'x <- 1\r\ny <- 2\r\nz <- 3!');
            quiet();
            // (the browser notes the server's "not text", at times only after the page shows it)
            const noted = page.waitForEvent('console', (message) => message.type() === 'error');
            await page.locator('.files').getByRole('link', { name: 'b.dat' }).click();
            await shows(page.locator('.empty'), 'not text');
            await noted;
            complaints = [];
            await page.close();
            await clear(folder);
        });

        test('restart and run all, clear, go back to the earlier version, shut down', async () => {
            const { page, path, cell, status } = await open([code('try: n += 1\nexcept NameError: n = 1\nprint("n is", n)')]);
            const more = async (menu: string, what: string, action?: string): Promise<void> => {
                await choose(page, menu, what);
                if (action) await page.getByRole('dialog').getByRole('button', { name: action, exact: true }).click();
            };
            const run = page.getByRole('button', { name: 'Run all' });
            await run.click();
            await shows(cell(0).locator('.outputs'), 'n is 1');
            await run.click();
            await shows(cell(0).locator('.outputs'), 'n is 2');
            await more('Kernel', 'Restart and run all', 'Restart and run');
            await shows(cell(0).locator('.outputs'), 'n is 1');
            await ready(status);
            await more('Edit', 'Clear all outputs');
            await cell(0).locator('.outputs > *').first().waitFor({ state: 'detached' });

            await cell(0).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.type(' # added');
            await page.keyboard.press('Control+s');
            await saved(page);
            assert.match(String((await read(path)).cells[0].source), /added/);
            await more('File', 'Go back to the earlier version', 'Go back');
            await cell(0).getByText('added').waitFor({ state: 'detached' });
            await cell(0).waitFor();
            assert.doesNotMatch(String((await read(path)).cells[0].source), /added/);

            await ready(status);
            await more('Kernel', 'Shut down the kernel', 'Shut down');
            await page.locator('header .status.none').waitFor();
            await run.click();
            await shows(cell(0).locator('.outputs'), 'n is 1');
            await ready(status);
            quiet();

            // Shut down from elsewhere: the page notices, and starts another when it is needed
            const session = (await api('GET', 'sessions') as unknown as { id: string; path: string }[]).find((one) => one.path === path)!;
            await api('DELETE', `sessions/${session.id}`);
            await page.locator('header .status.none').waitFor();
            await run.click();
            await shows(cell(0).locator('.outputs'), 'n is 1');
            await page.close();
            complaints = []; // (the lost connection)
        });

        test('text is written, then shown; raw is left as it is', async () => {
            const { page, path, cell } = await open([code('')], 'python');
            const kind = page.getByLabel('Kind of cell');
            await kind.selectOption('markdown');
            await shows(cell(0), '# A heading');
            assert.ok(await cell(0).getByRole('button', { name: 'Done' }).isDisabled());
            await cell(0).locator('.cm-content').click();
            await page.keyboard.type('# Plan of **work**');
            const back = (selector: string) => cell(0).locator(selector).evaluate((element) => getComputedStyle(element).backgroundColor);
            assert.strictEqual(await back('.editor'), await page.locator('body').evaluate((element) => getComputedStyle(element).backgroundColor));
            await cell(0).getByRole('button', { name: 'Done' }).click();
            await shows(cell(0).locator('h1'), 'Plan of work');
            // One click, and it is written in where that was; its lines stay lines
            await cell(0).locator('strong').click();
            await page.keyboard.press(END);
            for (const line of ['one', 'two']) {
                await page.keyboard.press('Enter');
                await page.keyboard.type(line);
            }
            await cell(0).getByRole('button', { name: 'Done' }).click();
            assert.strictEqual(await cell(0).locator('.rendered p').innerText(), 'one\ntwo');
            await kind.selectOption('raw');
            await shows(cell(0).locator('.cm-content'), '# Plan of **work**');
            await page.keyboard.press('Control+s');
            await saved(page);
            assert.strictEqual((await read(path)).cells[0]!.cell_type, 'raw');
            await page.close();
        });

        test('runs all, stops at an error, and saves what came out', async () => {
            const { page, path, cell, status } = await open([
                { cell_type: 'markdown', metadata: { ours: 1 }, source: '# Title $x^2$ <b>not bold</b>' },
                code('for i in range(3): print(i)\n6 * 7'), code('1/0'), code('print("never")')
            ], 'python', { theirs: { kept: true } });
            await cell(0).locator('h1 .katex').first().waitFor();
            assert.strictEqual(await cell(0).locator('b').count(), 0);
            await page.getByRole('button', { name: 'Run all' }).click();
            await shows(cell(1).locator('.outputs'), /0\s+1\s+2\s+42/);
            await shows(cell(2).locator('.failure'), 'ZeroDivisionError');
            await ready(status);
            await page.locator('.cell:is(.waiting, .running)').first().waitFor({ state: 'detached' });
            assert.strictEqual(await cell(3).locator('.outputs').count(), 0);
            await page.keyboard.press('Control+s');
            await saved(page);
            const file = await read(path);
            assert.deepStrictEqual(file.metadata.theirs, { kept: true });
            assert.strictEqual(file.cells[0].metadata.ours, 1);
            assert.strictEqual(file.cells[1].outputs.at(-1).output_type, 'execute_result');
            assert.strictEqual(file.cells[2].outputs.at(-1).ename, 'ZeroDivisionError');
            quiet();
        });

        test('writing with the keyboard; after a reload the kernel and its variables are still there', async () => {
            const { page, cell, status } = await open([]);
            await page.locator('.add').getByRole('button', { name: 'Add code' }).click();
            await page.keyboard.type('kept = 5');
            await page.keyboard.press('Shift+Enter');
            await page.keyboard.type('kept + 1');
            await page.keyboard.press('Control+Enter');
            await shows(cell(1).locator('.outputs'), '6');
            // the commands, as fast as they come
            for (const key of ['Escape', 'b', 'd', 'd', 'z', 'm', 'Enter']) await page.keyboard.press(key);
            await page.keyboard.type('**text**');
            await page.keyboard.press('Control+Enter');
            await shows(cell(2).locator('strong'), 'text');
            await page.keyboard.press('Control+s');
            await saved(page);
            await page.reload();
            await ready(status);
            await shows(cell(2).locator('strong'), 'text');
            await cell(1).locator('.cm-content').click();
            await page.keyboard.press('End');
            await page.keyboard.type('0');
            await page.keyboard.press('Control+Enter');
            await shows(cell(1).locator('.outputs'), '15');
            quiet();
        });

        test('a file that was changed elsewhere is not written over', async () => {
            const { page, path, cell } = await open([code('mine = 1')]);
            const theirs = await read(path);
            theirs.cells[0].source = 'theirs = 1';
            // (a file's time may count whole milliseconds)
            await new Promise((resolve) => setTimeout(resolve, 50));
            await write(path, theirs);
            await cell(0).locator('.cm-content').click();
            await page.keyboard.type('x');
            await page.keyboard.press('Control+s');
            await shows(page.getByRole('alert'), 'changed elsewhere');
            assert.strictEqual([(await read(path)).cells[0].source].flat().join(''), 'theirs = 1');
            await page.getByRole('button', { name: 'Open the other version' }).click();
            await shows(cell(0).locator('.cm-content'), 'theirs = 1');
            await cell(0).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.type('0');
            await page.keyboard.press('Control+s');
            await saved(page);
            assert.strictEqual([(await read(path)).cells[0].source].flat().join(''), 'theirs = 10');
            quiet();
        });

        test('input, a password, and Stop while it is asked for', async () => {
            const { page, cell, status } = await open([code('n = input("Who? "); print("hi", n)'), code('import getpass; getpass.getpass("Secret: ")'), code('1 + 1')]);
            await cell(0).getByRole('button', { name: 'Run this cell' }).click();
            await cell(0).locator('.ask input').fill('Ada');
            await page.keyboard.press('Enter');
            await shows(cell(0).locator('.outputs'), /Who\? Ada\s+hi Ada/);
            await cell(1).getByRole('button', { name: 'Run this cell' }).click();
            assert.strictEqual(await cell(1).locator('.ask input').getAttribute('type'), 'password');
            assert.strictEqual(await status.getAttribute('title'), 'Working');
            await page.getByRole('button', { name: 'Stop' }).click();
            await shows(cell(1).locator('.failure'), 'KeyboardInterrupt');
            await cell(2).getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(2).locator('.outputs'), '2');
            quiet();
        });

        test('a cell that fails stops those that wait, and says so; each can still be run', async () => {
            const { page, cell } = await open([code('nowhere'), code('6 * 7')]);
            await page.getByRole('button', { name: 'Run all' }).click();
            await shows(cell(0).locator('.failure'), r ? /^Traceback[^]*line 1, in <module>\s+NameError/ : /Traceback[^]*line 1[^]*NameError: name 'nowhere'/);
            assert.doesNotMatch(await cell(0).locator('.failure').innerText(), /_carpo_/);
            await shows(cell(1).locator('.said'), 'Skipped: an earlier cell failed');
            // As in Jupyter: a number is which run it was, not which cell
            await shows(cell(0).locator('.gutter'), '1');
            assert.strictEqual(await cell(1).locator('.gutter').innerText(), '');
            await cell(1).locator('.cm-content').click();
            await page.keyboard.press('Control+Enter');
            await shows(cell(1).locator('.outputs'), '42');
            await shows(cell(1).locator('.count'), '[2]');
            assert.doesNotMatch(await cell(1).locator('.said').innerText(), /Skipped/);
            // Jupyter's tag raises-exception: the others go on
            await cell(0).locator('.cm-content').click();
            await page.getByRole('button', { name: 'Run', exact: true }).click();
            await page.getByRole('button', { name: 'Go on if this cell fails' }).click();
            await page.getByRole('button', { name: 'Run all' }).click();
            await shows(cell(1).locator('.gutter'), '4');
            await shows(cell(1).locator('.outputs'), '42');
            await shows(cell(0).locator('.failure'), /NameError/);
            quiet();
        });

        test('completion and help', async () => {
            const { page, cell, status } = await open([code('import statistics')]);
            await cell(0).getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(0).locator('.gutter'), /\d+/);
            await ready(status);
            await cell(0).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.press('Enter');
            await page.keyboard.type('statistics.harmonic_m', { delay: 20 });
            await shows(page.locator('.cm-tooltip li'), 'harmonic_mean');
            // (the editor takes no answer in the first moment after the list came up)
            await page.waitForTimeout(200);
            await page.keyboard.press('Tab');
            await shows(cell(0).locator('.cm-content'), 'statistics.harmonic_mean');
            await page.keyboard.press('Shift+Tab');
            await shows(page.getByRole('complementary', { name: 'Help' }), 'harmonic mean of');
            quiet();
        });

        test('the HTML of an output reaches neither the page nor the server', async () => {
            const html = `<p id="said">...</p><script>
                const tries = { page: () => parent.document.title, cookie: () => document.cookie, storage: () => localStorage.length };
                const said = Object.entries(tries).map(([name, act]) => { try { act(); return name + ' open'; } catch { return name + ' closed'; } });
                fetch('../api/contents').then((r) => said.push('api ' + (r.ok ? 'open' : 'closed')), () => said.push('api closed'))
                    .then(() => { document.getElementById('said').textContent = said.join(', '); });
            </script>`;
            const { page } = await open([{ ...code('0'), outputs: [
                { output_type: 'display_data', metadata: {}, data: { 'text/html': html } },
                { output_type: 'display_data', metadata: {}, data: { 'image/svg+xml': '<svg xmlns="http://www.w3.org/2000/svg" width="9" height="9" onload="parent.hacked = 1"><script>parent.hacked = 1</script></svg>' } }
            ] }, { cell_type: 'markdown', metadata: {}, source: '<img src=x onerror="window.hacked=1"> [a](javascript:window.hacked=1)' }]);
            await shows(page.frameLocator('.outputs iframe').locator('#said'), 'page closed, cookie closed, storage closed, api closed');
            assert.strictEqual(await page.evaluate('window.hacked'), undefined);
            assert.strictEqual(await page.locator('.markdown a[href^="javascript"]').count(), 0);
            complaints = []; // (the browser says what it refused)
        });

        test('a lost connection: the output goes on where it was', async () => {
            const { page, cell, status } = await open([code('import time\nfor i in range(8): print(i, flush=True); time.sleep(.25)\nprint("done")')]);
            await page.addInitScript(() => {
                const { send } = WebSocket.prototype;
                WebSocket.prototype.send = function (data) {
                    (window as any).socket = this;
                    send.call(this, data);
                };
            });
            await page.reload();
            await cell(0).getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(0).locator('.outputs'), '1');
            await page.evaluate('window.socket.close()');
            await page.locator('header .status.lost').waitFor();
            await shows(cell(0).locator('.outputs'), 'done');
            await page.locator('.cell.idle').waitFor();
            await ready(status);
            quiet();
        });

        test('light and dark: as the system, or as chosen', async () => {
            const { page } = await open([]);
            const back = (): Promise<string> => page.evaluate('getComputedStyle(document.body).backgroundColor');
            assert.strictEqual(await back(), 'rgb(255, 255, 255)');
            await page.emulateMedia({ colorScheme: 'dark' });
            assert.strictEqual(await back(), 'rgb(19, 16, 25)');
            const colours = async (what: string): Promise<void> => {
                await page.getByRole('button', { name: 'Colours' }).click();
                await page.locator('.menu').getByText(what, { exact: true }).click();
            };
            await colours('Light');
            assert.strictEqual(await back(), 'rgb(255, 255, 255)');
            await colours('As the system');
            quiet();
        });

        test('cells are split, merged, cut, pasted, undone, hidden and folded', async () => {
            const { page, path, cell } = await open([{ cell_type: 'markdown', metadata: {}, source: '# Part' }, code('a = 1\nb = 2'), code('print("c")')]);
            const count = (n: number): Promise<void> => page.waitForFunction((wanted) => document.querySelectorAll('.cell').length === wanted, n).then(() => undefined);
            await cell(1).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.press('Home');
            await page.keyboard.press('Control+Shift+Minus');
            await count(4);
            await shows(cell(2).locator('.cm-content'), 'b = 2');
            await cell(1).locator('.cm-content').click();
            await cell(1).getByRole('button', { name: 'Merge with next' }).click();
            await count(3);
            await shows(cell(1).locator('.cm-content'), /a = 1\s*b = 2/);
            await page.keyboard.press('Escape');
            for (const [key, n] of [['x', 2], ['v', 3], ['z', 2], ['z', 3], ['z', 4], ['z', 3]] as const) {
                await page.keyboard.press(key);
                await count(n);
            }
            // Undone in the text is what was written there, and not what the page did with the cells
            await cell(1).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.type('0');
            await page.keyboard.press(UNDO);
            await page.keyboard.press(UNDO);
            await shows(cell(1).locator('.cm-content'), /^a = 1\s*b = 2$/);

            await cell(2).getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(2).locator('.outputs'), 'c');
            await shows(cell(2).locator('.said'), / s$/);
            await cell(2).locator('.cm-content').click();
            await cell(2).getByRole('button', { name: 'Hide output' }).click();
            await cell(2).locator('.outputs').waitFor({ state: 'detached' });
            await choose(page, 'View', 'Hide all code');
            await shows(cell(1), 'Code hidden');
            await page.keyboard.press('Control+s');
            await saved(page);
            const { cells } = await read(path);
            delete cells[2].metadata.trusted; // (Jupyter's own word, which is not in the file)
            assert.deepStrictEqual(cells[2].metadata, { jupyter: { outputs_hidden: true, source_hidden: true } });
            assert.ok(cells[2].outputs.length, 'hidden, and still there');
            await choose(page, 'View', 'Show all code');
            await cell(0).hover();
            await cell(0).getByRole('button', { name: 'Fold this section' }).click();
            await count(1);
            await shows(cell(0), '2 cells are folded away');
            // What is found opens the section again
            await page.keyboard.press('Control+f');
            await page.keyboard.type('B = ');
            await count(3);
            await shows(page.locator('.find [role=status]'), '1 of 1');
            await page.getByLabel('Replace with').fill('bb = ');
            await page.getByRole('button', { name: 'Replace all' }).click();
            await shows(cell(1).locator('.cm-content'), 'bb = 2');
            await page.keyboard.press('Escape');
            await page.locator('.find').waitFor({ state: 'detached' });
            await page.getByRole('button', { name: 'Undo', exact: true }).click();
            await shows(cell(1).locator('.cm-content'), /1\s*b = 2/);
            quiet();
            await page.close();
        });

        test('variables, closer and as a table', async () => {
            const { page, cell } = await open([code('import statistics\nword = "moon"\nmany = list(range(5))')]);
            await cell(0).getByRole('button', { name: 'Run this cell' }).click();
            const panel = page.getByRole('complementary', { name: 'Variables' });
            if (!r) {
                await shows(panel, 'can\'t list variables');
            } else {
                await shows(panel.getByRole('button', { name: 'word' }), 'moon');
                await shows(panel.getByRole('button', { name: 'many' }), '[0, 1, 2, 3, 4]');
                const other = await open([code('cars <- datasets::cars; both <- iris')], 'R');
                await other.cell(0).getByRole('button', { name: 'Run this cell' }).click();
                const there = other.page.getByRole('complementary', { name: 'Variables' });
                await there.getByRole('button', { name: 'both' }).click();
                await shows(there, /setosa \(50\)/);
                await there.getByRole('button', { name: 'cars' }).click();
                await shows(there, '4 to 25');
                await there.getByRole('button', { name: 'both' }).click();
                await there.getByRole('button', { name: 'Open as a table' }).click();
                const table = other.page.getByRole('dialog', { name: 'both' });
                await shows(table, 'Rows 1 to 100 of 150');
                await table.getByRole('button', { name: 'Next' }).click();
                await shows(table, 'Rows 101 to 150 of 150');
                await shows(table.locator('tbody tr').last(), 'virginica');
                await other.page.close();
            }
            quiet();
            await page.close();
        });

        test('exported as a script and as a page; saved by itself', async () => {
            const { page, path, cell } = await open([
                { cell_type: 'markdown', metadata: {}, source: '# Title $x^2$\n<script>window.hacked = 1</script>' }, code('print("<b>out</b>")'),
                { ...code('0'), outputs: [{ output_type: 'display_data', metadata: {}, data: { 'text/html': '<i id="there">said "so"</i><script>document.body.append(" ran")</script>' } }] }
            ]);
            await cell(1).getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(1).locator('.outputs'), '<b>out</b>');
            const file = join(temporaryFolder(), 'exported.html');
            const exported = async (what: string): Promise<string> => {
                const down = page.waitForEvent('download');
                await choose(page, 'File', what);
                await (await down).saveAs(file);
                return readFileSync(file, 'utf8');
            };
            assert.strictEqual(await exported('Export as a script (.py)'), '# # Title $x^2$\n# <script>window.hacked = 1</script>\n\nprint("<b>out</b>")\n\n0\n');
            const html = await exported('Export as a web page (.html)');
            const alone = await context.newPage();
            await alone.goto(pathToFileURL(file).href);
            await shows(alone.locator('h1'), 'Title');
            assert.strictEqual(await alone.locator('math').count(), 1);
            await shows(alone.locator('pre.output'), '<b>out</b>');
            await shows(alone.frameLocator('iframe').locator('body'), 'said "so" ran');
            assert.strictEqual(await alone.evaluate('window.hacked'), undefined);
            assert.doesNotMatch(html, /(src|href)="?https?:/, 'it needs nothing from elsewhere');
            await alone.close();
            await page.locator('header [role=status]', { hasText: /^Saved$/ }).waitFor({ timeout: 15_000 });
            assert.match(JSON.stringify((await read(path)).cells[1].outputs), /out/);
            // Left at once after a change: that is saved, too
            await cell(1).locator('.cm-content').click();
            await page.keyboard.press(END);
            await page.keyboard.type(' # last');
            await page.locator('a.brand').click();
            await page.locator('.home').waitFor();
            assert.match(String((await read(path)).cells[1].source), /# last/);
            quiet();
            await page.close();
        });

        test('on a phone: a command found by its name, and nothing wider than the screen', async () => {
            const { page, cell } = await open([{ cell_type: 'markdown', metadata: {}, source: '# A heading that is long enough to need two lines' }, code(`print("${'long '.repeat(30)}")`)]);
            await page.setViewportSize({ width: 390, height: 780 });
            await page.reload();
            await cell(1).locator('.cm-content').click();
            await page.locator('.bottom').getByRole('button', { name: 'Run this cell' }).click();
            await shows(cell(1).locator('.outputs'), 'long long');
            await page.getByRole('button', { name: 'All commands' }).click();
            await page.getByLabel('Find a command').fill('clear out');
            await page.keyboard.press('Enter');
            await cell(1).locator('.outputs').waitFor({ state: 'detached' });
            await page.locator('.bottom').getByRole('button', { name: 'Variables' }).click();
            await page.getByRole('complementary', { name: 'Variables' }).waitFor();
            assert.ok(await page.evaluate('document.documentElement.scrollWidth <= innerWidth && document.querySelector(".cells").scrollWidth <= document.querySelector(".cells").clientWidth'));
            quiet();
            await page.close();
        });

        test('R: a plot, help and readline', { skip: !r && 'no R kernel there' }, async () => {
            const { page, cell, status } = await open([code('plot(1:3)'), code('x <- readline("Age: "); as.numeric(x) + 1'), code('readline')], 'R');
            await cell(0).getByRole('button', { name: 'Run this cell' }).click();
            await cell(0).locator('.outputs img[src^="data:image/png"]').waitFor();
            await cell(1).getByRole('button', { name: 'Run this cell' }).click();
            await cell(1).locator('.ask input').fill('41');
            await page.keyboard.press('Enter');
            await shows(cell(1).locator('.outputs'), '42');
            await cell(1).getByRole('button', { name: 'Run this cell' }).click();
            await cell(1).locator('.ask').waitFor();
            await page.getByRole('button', { name: 'Stop' }).click();
            await cell(1).locator('.ask').waitFor({ state: 'detached' });
            await ready(status);
            await cell(2).locator('.cm-content').click();
            await page.keyboard.press('End');
            await page.keyboard.press('Shift+Tab');
            await shows(page.frameLocator('.help iframe').locator('body'), 'Read a Line from the Terminal');
            quiet();
        });
    });
}
