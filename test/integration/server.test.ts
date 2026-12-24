// Themisto opened to others: who gets in, from which pages, and the Jupyter Server API.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { spawnSync } from 'node:child_process';
import { createServer } from 'node:http';
import type { AddressInfo } from 'node:net';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { canRun, jupyterPath, R_HOME, Socket, Themisto, temporaryFolder, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';

test('the default supervisor refuses web pages and wrong tokens, as ever', { skip }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    assert.notStrictEqual(server.ready.wsPort, server.ready.httpPort);
    assert.strictEqual((await server.fetch('/sessions')).status, 200);
    assert.strictEqual((await server.fetch('/sessions', { token: '' })).status, 401);
    assert.strictEqual((await server.fetch('/sessions', { headers: { origin: server.http } })).status, 403);
    for (const path of ['/login', '/api', '/api/contents']) assert.strictEqual((await server.fetch(path)).status, 404, path);
});

test('it does not start more open than was meant', { skip }, () => {
    const refused = (args: string[], env: Record<string, string>, why: RegExp) => {
        const run = spawnSync(THEMISTO, args, { env: { ...process.env, JOVIAN_SUPERVISOR_TOKEN: TOKEN, ...env }, encoding: 'utf8', timeout: 20_000 });
        assert.strictEqual(run.status, 1, `${args.join(' ')}: ${run.stdout}${run.stderr}`);
        assert.match(run.stderr, why);
    };
    refused(['--host', '0.0.0.0'], {}, /unencrypted/);
    refused(['--host', '0.0.0.0', '--no-auth', '--insecure-http'], {}, /--no-auth/);
    refused(['--jupyter', '--no-auth'], {}, /--no-auth/);
    refused(['--host', '0.0.0.0', '--insecure-http'], { JOVIAN_SUPERVISOR_TOKEN: 'short' }, /too short/);
    refused(['--allow-origin', 'example.com'], {}, /not an origin/);
    refused(['--port', '0'], { THEMISTO_PASSWORD_HASH: 'my password' }, /--hash-password/);
    refused(['--jupyterhub'], {}, /JUPYTERHUB_API_TOKEN/);
});

test('finding what is installed', { skip }, async (t) => {
    const folder = jupyterPath();
    const env = { ...process.env, R_HOME: '', JUPYTER_PATH: folder };
    const find = (...args: string[]) => JSON.parse(spawnSync(THEMISTO, ['--find', ...args], { env, encoding: 'utf8', timeout: 60_000 }).stdout);

    await t.test('from the command line, with no supervisor', () => {
        const found = find('r');
        assert.ok(found.installations.length > 0 && found.chosen.usable, JSON.stringify(found));
        assert.strictEqual(find('r', `--home=${folder}`).chosen, null);
        assert.strictEqual(find('r', `--home=${R_HOME}`, '--min-version=99').chosen.meetsMinimum, false);
        const kernel = find('jupyter').kernels.find((k: { name: string }) => k.name === 'test-r');
        assert.strictEqual(kernel.usable, true);
        assert.strictEqual(kernel.resourceDir, join(folder, 'kernels', 'test-r'));
        assert.strictEqual(spawnSync(THEMISTO, ['--find', 'julia'], { encoding: 'utf8', timeout: 20_000 }).status, 1);
    });

    await t.test('from a running one, which also finds the R of a session that names none', async () => {
        const server = await Themisto.start([], { R_HOME: '' });
        t.after(() => server.stop());
        assert.deepStrictEqual(await (await server.fetch('/runtimes/r')).json(), find('r'));
        assert.strictEqual((await (await server.fetch(`/runtimes/r?home=${encodeURIComponent(R_HOME!)}`)).json()).chosen.source, 'setting');
        assert.strictEqual((await server.fetch('/runtimes/julia')).status, 404);
        assert.strictEqual((await server.fetch('/runtimes/r', { token: '' })).status, 401);
        const created = await server.fetch('/sessions', { method: 'POST', headers: { 'content-type': 'application/json' }, body: '{}' });
        const session = await created.json();
        assert.strictEqual(created.status, 200, JSON.stringify(session));
        assert.strictEqual(session.options.rHome, find('r').chosen.home);
    });
});

test('logging in with a password', { skip }, async (t) => {
    const hash = spawnSync(THEMISTO, ['--hash-password'], { input: 'open sesame\n', encoding: 'utf8' }).stdout.trim();
    const server = await Themisto.start(['--port', '0', '--base-url', '/lab'], { THEMISTO_PASSWORD_HASH: hash });
    t.after(() => server.stop().catch(() => undefined));
    const get = (path: string, headers: Record<string, string> = {}) => server.fetch(path, { token: '', headers });
    const login = (password: string, headers: Record<string, string> = {}) =>
        server.fetch('/lab/login', { method: 'POST', token: '', headers: { 'content-type': 'application/x-www-form-urlencoded', ...headers }, body: new URLSearchParams({ password, next: '//evil.com' }).toString() });

    const sent = await get('/lab/sessions', { accept: 'text/html' });
    assert.strictEqual(sent.status, 302);
    assert.strictEqual(sent.headers.get('location'), '/lab/login?next=%2flab%2fsessions');
    assert.match(await (await get('/lab/login')).text(), /type="password"/);

    assert.strictEqual((await login('wrong')).status, 401);
    assert.strictEqual((await login('open sesame', { origin: 'https://evil.com' })).status, 403);
    const done = await login('open sesame', { origin: server.http });
    assert.strictEqual(done.status, 303);
    assert.strictEqual(done.headers.get('location'), '/lab/'); // not evil.com
    const setCookie = done.headers.get('set-cookie')!;
    assert.match(setCookie, /HttpOnly; SameSite=Lax/);
    const cookie = setCookie.split(';')[0];

    assert.strictEqual((await get('/lab/sessions', { cookie })).status, 200);
    // the password itself is no token
    assert.strictEqual((await server.fetch('/lab/sessions', { token: 'open sesame' })).status, 401);
    // another site's page makes the browser send the cookie, but not a page's origin we trust -- or none at all
    const create = (headers: Record<string, string>) => server.fetch('/lab/sessions', { method: 'POST', token: '', headers, body: '{"kernelName":"none"}' });
    assert.strictEqual((await create({ cookie })).status, 401);
    assert.strictEqual((await create({ cookie, origin: 'https://evil.com' })).status, 403);
    assert.notStrictEqual((await create({ cookie, origin: server.http })).status, 401);

    const url = `${server.ws}/lab/sessions/none/messages`;
    await assert.rejects(new Socket(url, { cookie }).opened);
    await assert.rejects(new Socket(url, { cookie, origin: 'https://evil.com' }).opened);
    const socket = new Socket(url, { cookie, origin: server.http });
    await socket.opened;
    assert.strictEqual((await socket.closed).code, 1008); // in, but there is no such session

    let last = 0;
    for (let i = 0; i < 11 && last !== 429; i++) last = (await login('guess')).status;
    assert.strictEqual(last, 429);
    assert.strictEqual((await login('open sesame')).status, 429);
    await server.fetch('/lab/shutdown', { method: 'POST' });
});

test('a web application on another site', { skip }, async (t) => {
    const app = 'https://app.example.com';
    const server = await Themisto.start(['--allow-origin', app]);
    t.after(() => server.stop());
    const preflight = await server.fetch('/sessions', { method: 'OPTIONS', token: '', headers: { origin: app, 'access-control-request-method': 'POST' } });
    assert.strictEqual(preflight.status, 204);
    assert.strictEqual(preflight.headers.get('access-control-allow-origin'), app);
    const listed = await server.fetch('/sessions', { headers: { origin: app } });
    assert.strictEqual(listed.status, 200);
    assert.strictEqual(listed.headers.get('access-control-allow-origin'), app);
    assert.strictEqual((await server.fetch('/sessions', { headers: { origin: app }, token: '' })).status, 401);
    assert.strictEqual((await server.fetch('/sessions', { headers: { origin: 'https://evil.com' } })).status, 403);

    const { sessionId } = await server.createR();
    const socket = new Socket(`${server.ws}/sessions/${sessionId}/messages?token=${TOKEN}`, { origin: app });
    socket.opened.catch(() => undefined);
    await socket.waitFor((frame) => frame.type === 'ready');
    const big = 'x'.repeat(5_000_000);
    socket.send({ type: 'execute', id: 'big', code: `cat("${big}")`, options: {} });
    assert.strictEqual((await socket.finished('big')).content.status, 'ok');
    assert.strictEqual(socket.output('big').length, big.length);
    await assert.rejects(new Socket(`${server.ws}/sessions/${sessionId}/messages?token=wrong`, { origin: app }).opened);
    await socket.close();
});

test('the Jupyter Server API', { skip }, async (t) => {
    const root = temporaryFolder();
    writeFileSync(join(root, 'hello.R'), 'cat("hi")');
    mkdirSync(join(root, 'work'));
    const server = await Themisto.start(['--jupyter', '--root-dir', root], { JUPYTER_PATH: jupyterPath() });
    t.after(() => server.stop());
    const channels = async (id: string) => {
        const socket = new Socket(`${server.ws}/api/kernels/${id}/channels?session_id=x&token=${TOKEN}`);
        await socket.opened;
        return socket;
    };
    const type = (name: string, parent?: string) => (frame: any) => frame.header?.msg_type === name && (!parent || frame.parent_header.msg_id === parent);

    await t.test('the version, the kernels, and who is asking', async () => {
        assert.match((await server.json('/api')).version, /^2\./);
        assert.strictEqual((await server.fetch('/api/status', { token: '', headers: { authorization: `token ${TOKEN}` } })).status, 200);
        assert.ok((await server.json('/api/me')).identity.username);
        const specs = await server.json('/api/kernelspecs');
        assert.ok(specs.kernelspecs[specs.default]);
        const spec = specs.kernelspecs['test-r'];
        assert.strictEqual(spec.spec.display_name, 'Test R');
        assert.strictEqual(await (await server.fetch(spec.resources['logo-64x64'])).text(), 'not really a picture');
        assert.strictEqual((await server.fetch('/kernelspecs/test-r/..%2ftest-r%2fkernel.json')).status, 404);
        assert.strictEqual((await server.fetch('/api/kernels', { token: '' })).status, 401);
    });

    await t.test('a notebook: its session, code, restart, interrupt and end', async () => {
        const session = await server.json('/api/sessions', 'POST', { path: 'work/n.ipynb', name: 'n.ipynb', type: 'notebook', kernel: { name: 'test-r' } });
        const id = session.kernel.id;
        assert.strictEqual((await server.json('/api/sessions', 'POST', { path: 'work/n.ipynb', type: 'notebook', kernel: { name: 'test-r' } })).id, session.id);
        const [a, b] = await Promise.all([channels(id), channels(id)]);
        a.request('kernel_info_request', {}, 'info');
        assert.strictEqual((await a.waitFor(type('kernel_info_reply', 'info'))).channel, 'shell');
        a.request('execute_request', { code: 'cat(basename(getwd())); 1 + 1', silent: false, store_history: true, user_expressions: {}, allow_stdin: true, stop_on_error: true }, 'run');
        assert.strictEqual((await a.finished('run')).content.status, 'ok');
        assert.strictEqual(a.output('run'), 'work');
        await b.waitFor(type('execute_result', 'run'));
        assert.ok(!b.frames.some(type('execute_reply', 'run')));

        a.request('execute_request', { code: 'readline("name? ")', silent: false, store_history: true, user_expressions: {}, allow_stdin: true, stop_on_error: true }, 'ask');
        await a.waitFor(type('input_request', 'ask'));
        a.request('input_reply', { value: 'Ada', status: 'ok' }, 'answer', 'stdin');
        assert.match(JSON.stringify((await a.waitFor(type('execute_result', 'ask'))).content), /Ada/);

        a.request('execute_request', { code: 'Sys.sleep(30)', silent: false, store_history: true, user_expressions: {}, allow_stdin: true, stop_on_error: true }, 'sleep');
        await a.waitFor((frame) => type('status', 'sleep')(frame) && frame.content.execution_state === 'busy');
        assert.strictEqual((await server.json(`/api/kernels/${id}`)).execution_state, 'busy');
        assert.strictEqual((await server.fetch(`/api/kernels/${id}/interrupt`, { method: 'POST' })).status, 204);
        await a.waitFor(type('execute_reply', 'sleep'), 'the interrupted reply', 10_000);

        await server.json(`/api/kernels/${id}/restart`, 'POST');
        await b.waitFor((frame) => type('status')(frame) && frame.content.execution_state === 'restarting');
        a.request('execute_request', { code: 'cat("again")', silent: false, store_history: true, user_expressions: {}, allow_stdin: true, stop_on_error: true }, 'again');
        await a.finished('again');
        assert.strictEqual(a.output('again'), 'again');

        assert.strictEqual((await server.json(`/api/sessions/${session.id}`, 'PATCH', { path: 'work/m.ipynb' })).path, 'work/m.ipynb');
        assert.strictEqual((await server.fetch(`/api/sessions/${session.id}`, { method: 'DELETE' })).status, 204);
        await a.waitFor((frame) => type('status')(frame) && frame.content.execution_state === 'dead');
        await a.closed;
        assert.deepStrictEqual(await server.json('/api/kernels'), []);
        assert.deepStrictEqual(await server.json('/api/sessions'), []);
    });

    await t.test('files', async () => {
        const file = await server.json('/api/contents/hello.R');
        assert.strictEqual(file.content, 'cat("hi")');
        assert.deepStrictEqual((await server.json('/api/contents')).content.map((entry: any) => entry.name).sort(), ['hello.R', 'work']);
        const made = await server.fetch('/api/contents/work/a%20b.txt', { method: 'PUT', body: JSON.stringify({ type: 'file', format: 'text', content: 'text' }) });
        assert.strictEqual(made.status, 201);
        assert.strictEqual(readFileSync(join(root, 'work', 'a b.txt'), 'utf8'), 'text');
        assert.strictEqual((await server.json('/api/contents/work/a%20b.txt/checkpoints', 'POST')).id, 'checkpoint');
        await server.json('/api/contents/work/a%20b.txt', 'PATCH', { path: 'work/c.txt' });
        const raw = await server.fetch('/files/work/c.txt');
        assert.strictEqual(await raw.text(), 'text');
        assert.match(raw.headers.get('content-security-policy')!, /sandbox/);
        assert.strictEqual((await server.fetch('/api/contents/work/c.txt', { method: 'DELETE' })).status, 204);
        assert.ok(!existsSync(join(root, 'work', 'c.txt')));
        assert.strictEqual((await server.json('/api/contents', 'POST', { type: 'notebook' })).path, 'Untitled.ipynb');
        for (const path of ['..%2f..%2fsecret', '%2e%2e%2fsecret', 'C:%5cWindows%5cwin.ini']) {
            const response = await server.fetch(`/api/contents/${path}`);
            assert.strictEqual(response.status, 404, path);
            assert.ok((await response.json() as { message: string }).message);
        }
    });
});

test('as a JupyterHub user\'s server', { skip }, async (t) => {
    const scope = 'access:servers!server=ada/';
    const activity: any[] = [];
    const users: Record<string, object> = {
        'token-ada': { name: 'ada', scopes: [scope] },
        'token-eve': { name: 'eve', scopes: ['access:servers!server=eve/'] },
        'token-admin': { name: 'root', scopes: ['access:servers'] }
    };
    const hub = createServer((request, response) => {
        let body = '';
        request.on('data', (chunk) => (body += chunk));
        request.on('end', () => {
            const answer = (status: number, json: object) => response.writeHead(status, { 'content-type': 'application/json', 'x-jupyterhub-version': '5.0.0' }).end(JSON.stringify(json));
            const token = request.headers.authorization?.replace('token ', '') ?? '';
            if (request.url === '/hub/api/user') return users[token] ? answer(200, users[token]) : answer(403, {});
            if (request.url === '/hub/api/oauth2/token') {
                const form = new URLSearchParams(body);
                const right = form.get('client_secret') === 'server-token' && form.get('client_id') === 'jupyterhub-user-ada';
                return right && form.get('code') === 'good' ? answer(200, { access_token: 'token-ada' }) : right && form.get('code') === 'eve' ? answer(200, { access_token: 'token-eve' }) : answer(400, {});
            }
            if (request.url === '/hub/api/users/ada/activity' && token === 'server-token') {
                activity.push(JSON.parse(body));
                return answer(200, {});
            }
            return answer(404, {});
        });
    });
    await new Promise<void>((resolve) => hub.listen(0, '127.0.0.1', resolve));
    t.after(() => hub.close());
    const api = `http://127.0.0.1:${(hub.address() as AddressInfo).port}/hub/api`;
    const root = temporaryFolder();
    const server = await Themisto.start(['--jupyterhub', '--port=0', `--root-dir=${root}`], {
        JUPYTERHUB_API_TOKEN: 'server-token',
        JUPYTERHUB_API_URL: api,
        JUPYTERHUB_ACTIVITY_URL: `${api}/users/ada/activity`,
        JUPYTERHUB_CLIENT_ID: 'jupyterhub-user-ada',
        JUPYTERHUB_SERVICE_PREFIX: '/user/ada/',
        JUPYTERHUB_SERVICE_URL: 'http://127.0.0.1:0/user/ada/',
        JUPYTERHUB_OAUTH_CALLBACK_URL: '/user/ada/oauth_callback',
        JUPYTERHUB_OAUTH_ACCESS_SCOPES: JSON.stringify([scope])
    });
    t.after(async () => {
        await server.fetch('/user/ada/shutdown', { method: 'POST', token: 'token-ada' });
        await server.stop();
    });
    const status = async (token: string, path = '/user/ada/api/kernels') => (await server.fetch(path, { token })).status;
    assert.strictEqual(server.ready.token, '');
    assert.strictEqual(await status('token-ada'), 200);
    assert.strictEqual(await status('token-admin'), 200);
    assert.strictEqual(await status('token-eve'), 401);
    assert.strictEqual(await status(TOKEN), 401); // only the hub's tokens count

    const start = await server.fetch('/user/ada/files/x', { token: '', headers: { accept: 'text/html' } });
    assert.strictEqual(start.status, 302);
    const location = new URL(start.headers.get('location')!, 'http://hub');
    assert.strictEqual(location.pathname, '/hub/api/oauth2/authorize');
    assert.strictEqual(location.searchParams.get('client_id'), 'jupyterhub-user-ada');
    const state = location.searchParams.get('state')!;
    const stateCookie = start.headers.get('set-cookie')!.split(';')[0];
    const callback = (code: string, cookie: string) =>
        server.fetch(`/user/ada/oauth_callback?code=${code}&state=${encodeURIComponent(state)}`, { token: '', headers: { cookie } });
    assert.strictEqual((await callback('good', '')).status, 400); // another browser's login
    assert.strictEqual((await callback('bad', stateCookie)).status, 403);
    assert.strictEqual((await callback('eve', stateCookie)).status, 403);
    // another tab sets out meanwhile: that is no end of this one's login
    const other = await server.fetch('/user/ada/files/y', { token: '', headers: { accept: 'text/html', cookie: stateCookie } });
    const otherCookie = other.headers.get('set-cookie')!.split(';')[0];
    assert.notStrictEqual(otherCookie.split('=')[0], stateCookie.split('=')[0]);
    const back = await callback('good', `${stateCookie}; ${otherCookie}; jupyterhub-session-id=s1`);
    assert.strictEqual(back.status, 302);
    assert.strictEqual(back.headers.get('location'), '/user/ada/files/x');
    const cookie = back.headers.getSetCookie().find((value) => !value.includes('-state-'))!.split(';')[0];
    const me = await server.fetch('/user/ada/api/me', { token: '', headers: { cookie: `${cookie}; jupyterhub-session-id=s1` } });
    assert.strictEqual(me.headers.get('x-jupyterhub-version'), '5.0.0'); // else the hub warns that it is too old
    // logged out at the hub, which takes its cookie back, or someone else logged in there since
    for (const now of [cookie, `${cookie}; jupyterhub-session-id=s2`]) {
        assert.strictEqual((await server.fetch('/user/ada/api/me', { token: '', headers: { cookie: now } })).status, 401);
    }
    assert.strictEqual((await me.json() as any).identity.username, 'ada');

    for (let i = 0; i < 40 && activity.length === 0; i++) await new Promise((resolve) => setTimeout(resolve, 250));
    assert.match(activity[0]?.servers['']?.last_activity ?? '', /^\d{4}-.*Z$/);
});

test('with --jupyter, a client may name this server itself as its Origin, as Python\'s do; others may not', { skip }, async (t) => {
    const server = await Themisto.start(['--jupyter', `--root-dir=${temporaryFolder()}`]);
    t.after(() => server.stop());
    const status = async (origin: string, token?: string) => (await server.fetch('/api/kernels', { headers: { origin }, ...(token === undefined ? {} : { token }) })).status;
    assert.strictEqual(await status(server.http), 200);
    assert.strictEqual(await status(server.http, ''), 401);
    assert.strictEqual(await status('https://elsewhere.example'), 403);
});

test('a connection it closes is closed, whatever it has started since', { skip }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const socket = new Socket(`${server.ws}/sessions/${sessionId}/messages?token=${TOKEN}`);
    await socket.waitFor((frame) => frame.type === 'ready');
    // another kernel, and the helper that answers for a busy one, both started while the socket was open
    await server.createR();
    socket.send({ type: 'execute', id: 'long', code: 'Sys.sleep(1.5); cat(1)' });
    await socket.waitFor((frame) => frame.type === 'executed');
    const closed = await Promise.race([socket.close(), new Promise((resolve) => setTimeout(resolve, 5000, 'still open'))]);
    assert.notStrictEqual(closed, 'still open');
});

// (Windows has no such signals; there a job object ends the kernels)
test('stopped by a signal, as JupyterHub, systemd and Ctrl+C do it, or killed: its kernels go with it', { skip: skip || (process.platform === 'win32' && 'POSIX signals') }, async () => {
    const alive = (pid: number) => {
        try {
            return process.kill(pid, 0);
        } catch {
            return false;
        }
    };
    const marker = join(temporaryFolder(), 'ended');
    // macOS has nothing that ends a killed one's
    for (const signal of ['SIGTERM', 'SIGINT', ...(process.platform === 'linux' ? ['SIGKILL'] : [])] as NodeJS.Signals[]) {
        const server = await Themisto.start();
        const { sessionId, pid } = await server.createR();
        await server.json(`/sessions/${sessionId}/execute`, 'POST', { code: `invisible(reg.finalizer(globalenv(), function(e) file.create("${marker}-${signal}"), onexit = TRUE))` });
        const busy = await server.createR();
        await server.json(`/sessions/${busy.sessionId}/jobs`, 'POST', { code: 'repeat {}' });
        process.kill(server.ready.pid, signal);
        for (let i = 0; i < 150 && [pid, busy.pid, server.ready.pid].some(alive); i++) await new Promise((resolve) => setTimeout(resolve, 100));
        assert.deepStrictEqual([pid, busy.pid, server.ready.pid].filter(alive), [], signal);
        assert.strictEqual(existsSync(`${marker}-${signal}`), signal !== 'SIGKILL', `${signal}: R ended by itself, or not`);
    }
});

test('a request whose JSON is not what it should be is told so', { skip }, async (t) => {
    const server = await Themisto.start(['--port', '0', '--jupyter', '--root-dir', temporaryFolder()]);
    t.after(() => server.stop());
    for (const [path, body] of [
        ['/sessions', '{"kernelType":["r"]}'],
        ['/sessions', '{"kernelType"'],
        ['/sessions', '[1]'],
        ['/api/contents', '{"type":["file"]}'],
        ['/api/kernels', '{"name":']
    ]) {
        const response = await server.fetch(path, { method: 'POST', body });
        assert.strictEqual(response.status, 400, `${path} ${body}: ${response.status}`);
        const answer = await response.json();
        assert.ok(answer.error ?? answer.message, JSON.stringify(answer));
    }
});

test('a path with characters that addresses escape: cookies and redirects are as the browser writes it', { skip }, async (t) => {
    const hub = createServer((request, response) => {
        const answer = (json: object) => response.writeHead(200, { 'content-type': 'application/json' }).end(JSON.stringify(json));
        request.resume();
        if (request.url === '/hub/api/oauth2/token') return answer({ access_token: 'token-zoe' });
        return answer({ name: 'zoë', scopes: ['access:servers!server=zoë/'] });
    });
    await new Promise<void>((resolve) => hub.listen(0, '127.0.0.1', resolve));
    t.after(() => hub.close());
    const prefix = '/user/zo%C3%AB%2Bo%27b/';
    const server = await Themisto.start(['--jupyterhub', '--port=0', `--root-dir=${temporaryFolder()}`], {
        JUPYTERHUB_API_TOKEN: 'server-token',
        JUPYTERHUB_API_URL: `http://127.0.0.1:${(hub.address() as AddressInfo).port}/hub/api`,
        JUPYTERHUB_CLIENT_ID: 'jupyterhub-user-zoe',
        JUPYTERHUB_SERVICE_PREFIX: prefix,
        JUPYTERHUB_OAUTH_ACCESS_SCOPES: '["access:servers!server=zoe/", "access:servers!server=zo\u00eb/"]'
    });
    t.after(async () => {
        await server.fetch(`${prefix}shutdown`, { method: 'POST', token: 'token-zoe' });
        await server.stop();
    });
    const start = await server.fetch(`${prefix}files/a%20b`, { token: '', headers: { accept: 'text/html' } });
    const stateCookie = start.headers.get('set-cookie')!;
    assert.ok(stateCookie.includes(`Path=${prefix};`), stateCookie);
    const state = new URL(start.headers.get('location')!, 'http://hub').searchParams.get('state')!;
    const back = await server.fetch(`${prefix}oauth_callback?code=x&state=${encodeURIComponent(state)}`, { token: '', headers: { cookie: stateCookie.split(';')[0] } });
    assert.strictEqual(back.headers.get('location'), `${prefix}files/a%20b`);
    assert.ok(back.headers.getSetCookie().every((cookie) => cookie.includes(`Path=${prefix};`)));
});
