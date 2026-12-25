// The notebook page (packages/notebook) as Themisto serves it: who gets it, and what a browser is told about it.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { mkdirSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { canRun, temporaryFolder, Themisto, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';

function page(): string {
    const folder = temporaryFolder();
    mkdirSync(join(folder, 'page', 'assets'), { recursive: true });
    writeFileSync(join(folder, 'page', 'index.html'), 'the page');
    writeFileSync(join(folder, 'page', 'frame.html'), 'the frame');
    writeFileSync(join(folder, 'page', 'assets', 'index-1.js'), 'the script');
    writeFileSync(join(folder, 'secret.txt'), 'not for anyone');
    return join(folder, 'page');
}

test('--notebook: the page, after a login', { skip }, async () => {
    const themisto = await Themisto.start(['--notebook', page(), '--root-dir', temporaryFolder()]);
    try {
        const get = (path: string, headers: Record<string, string> = {}): Promise<Response> => fetch(themisto.http + path, { redirect: 'manual', headers });
        const browser = { accept: 'text/html' };
        for (const path of ['/', '/notebook/']) {
            const sent = await get(path, browser);
            assert.strictEqual(sent.status, 302);
            assert.strictEqual(decodeURIComponent(sent.headers.get('location')!), `/login?next=${path}`);
        }
        assert.strictEqual((await get('/notebook/assets/index-1.js')).status, 401);

        const login = await fetch(`${themisto.http}/login`, {
            method: 'POST', redirect: 'manual', headers: { origin: themisto.http }, body: new URLSearchParams({ password: TOKEN, next: '/notebook/' })
        });
        assert.strictEqual(login.headers.get('location'), '/notebook/');
        const cookie = login.headers.get('set-cookie')!.split(';')[0]!;
        for (const path of ['/', '/notebook']) assert.strictEqual((await get(path, { ...browser, cookie })).headers.get('location'), '/notebook/');

        const index = await get('/notebook/', { cookie });
        assert.strictEqual(await index.text(), 'the page');
        assert.match(index.headers.get('content-type')!, /^text\/html/);
        const policy = index.headers.get('content-security-policy')!;
        assert.match(policy, /script-src 'self';/);
        assert.match(policy, /frame-ancestors 'none'/);

        // An output's HTML: a stranger to this server, also when its frame is opened as a page
        const frame = await get('/notebook/frame.html', { cookie });
        assert.match(frame.headers.get('content-security-policy')!, /^sandbox allow-scripts(?!.*allow-same-origin)/);

        const script = await get('/notebook/assets/index-1.js', { cookie });
        assert.match(script.headers.get('content-type')!, /^text\/javascript/);
        assert.match(script.headers.get('cache-control')!, /immutable/);

        const others = ['none.js', '..%2Fsecret.txt', 'assets/..%2F..%2Fsecret.txt', 'assets%5C..%5C..%5Csecret.txt', 'assets/'];
        for (const path of others) assert.strictEqual((await get(`/notebook/${path}`, { cookie })).status, 404, path);
        // What the page works with, which --notebook brings along
        assert.strictEqual((await get('/api/contents', { cookie })).status, 200);
        assert.strictEqual((await get('/api/kernelspecs', { cookie })).status, 200);
    } finally {
        await themisto.stop();
    }
});

test('--notebook under a path', { skip }, async () => {
    const themisto = await Themisto.start(['--notebook', page(), '--base-url', '/user/ada', '--root-dir', temporaryFolder()]);
    try {
        const headers = { authorization: `Bearer ${TOKEN}`, accept: 'text/html' };
        const first = await fetch(`${themisto.http}/user/ada/`, { redirect: 'manual', headers });
        assert.strictEqual(first.headers.get('location'), '/user/ada/notebook/');
        assert.strictEqual(await (await fetch(`${themisto.http}/user/ada/notebook/`, { headers })).text(), 'the page');
        assert.strictEqual((await fetch(`${themisto.http}/notebook/`, { headers })).status, 404);
        await fetch(`${themisto.http}/user/ada/shutdown`, { method: 'POST', headers });
    } finally {
        await themisto.stop();
    }
});

test('no page unless asked for, and not where it can\'t be', { skip }, async () => {
    const themisto = await Themisto.start(['--jupyter', '--root-dir', temporaryFolder()]);
    try {
        assert.strictEqual((await fetch(`${themisto.http}/notebook/`, { headers: { authorization: `Bearer ${TOKEN}` } })).status, 404);
    } finally {
        await themisto.stop();
    }
    await assert.rejects(Themisto.start(['--notebook', temporaryFolder()]), /the page is not in/);
    await assert.rejects(Themisto.start(['--notebook', page(), '--no-auth']), /--no-auth/);
    await assert.rejects(Themisto.start(['--notebook', page(), '--apps', temporaryFolder()]), /--apps/);
});

test('a file that nobody writes has the same time however often it is asked for', { skip }, async () => {
    const root = temporaryFolder();
    writeFileSync(join(root, 'a.txt'), 'a');
    const written = statSync(join(root, 'a.txt')).mtimeMs;
    const themisto = await Themisto.start(['--jupyter', '--root-dir', root]);
    try {
        const times = new Set<string>();
        for (let i = 0; i < 300; i++) times.add((await themisto.json<{ last_modified: string }>('/api/contents/a.txt?content=0')).last_modified);
        assert.strictEqual(times.size, 1, [...times].join(' '));
        assert.ok(Math.abs(Date.parse([...times][0]!) - written) < 2, `${[...times][0]} is not ${new Date(written).toISOString()}`);
    } finally {
        await themisto.stop();
    }
});
