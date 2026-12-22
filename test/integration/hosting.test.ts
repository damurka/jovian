// Shiny apps served to visitors (--apps), through the real supervisor and the real shiny.
import { test, type TestContext } from 'node:test';
import * as assert from 'node:assert';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, rmSync, writeFileSync } from 'node:fs';
import { request } from 'node:http';
import { join } from 'node:path';
import { canRun, R_HOME, Socket, temporaryFolder, Themisto, THEMISTO, TOKEN } from './themisto.ts';

const rscript = R_HOME ? join(R_HOME, 'bin', process.platform === 'win32' ? 'Rscript.exe' : 'Rscript') : '';
const hasShiny = canRun && spawnSync(rscript, ['-e', 'cat(requireNamespace("shiny", quietly = TRUE))'], { encoding: 'utf8' }).stdout.endsWith('TRUE');
const skip = !hasShiny && 'themisto, elara, R or shiny is missing';
const pause = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

/** An app whose page says which process it is, and that answers a few other requests as an app may. */
const APP = String.raw`
library(shiny)
cat("app is starting\n")
ui <- function(req) {
    path <- req$PATH_INFO
    if (path == "/echo") {
        body <- req$rook.input$read()
        return(httpResponse(200, "text/plain", paste0(req$REQUEST_METHOD, " ", length(body), " ", req$CONTENT_TYPE, " ", tools::md5sum(bytes = body))))
    }
    if (path == "/headers") {
        names <- grep("^HTTP_|QUERY", ls(req), value = TRUE)
        return(httpResponse(200, "application/json", jsonlite::toJSON(mget(names, req), auto_unbox = TRUE)))
    }
    if (path == "/away") return(httpResponse(302, "text/plain", "", list(Location = "/there?x=1")))
    if (path == "/none") return(httpResponse(404, "text/plain", "not this one"))
    if (path == "/big") return(httpResponse(200, "application/octet-stream", as.raw(rep_len(0:255, 3e6))))
    if (path != "/") return(NULL)
    fluidPage(sprintf("process %d", Sys.getpid()), Sys.getenv("APP_TEXT"), textOutput("said"))
}
attr(ui, "http_methods_supported") <- c("GET", "POST", "PUT", "DELETE", "HEAD")
server <- function(input, output, session) {
    output$said <- renderText(paste("heard", input$text))
    observeEvent(input$crash, quit(save = "no", status = 3))
    observeEvent(input$stop, stopApp(stop("the app gave up")))
}
shinyApp(ui, server, uiPattern = ".*")
`;

function app(folder: string, name: string, code = APP): string {
    mkdirSync(join(folder, name), { recursive: true });
    writeFileSync(join(folder, name, 'app.R'), code);
    return join(folder, name);
}

/** A visitor's browser: a login's cookie and the app's. */
class Visitor {
    readonly server: Themisto;
    readonly cookies = new Map<string, string>();
    constructor(server: Themisto) {
        this.server = server;
    }
    get cookie(): string {
        return [...this.cookies].map(([name, value]) => `${name}=${value}`).join('; ');
    }
    async fetch(path: string, init: RequestInit = {}): Promise<Response> {
        const response = await this.server.fetch(path, { ...init, token: '', headers: { cookie: this.cookie, accept: 'text/html', ...(init.headers as object) } });
        for (const cookie of response.headers.getSetCookie()) {
            const [, name, value] = /^([^=]+)=([^;]*)/.exec(cookie)!;
            this.cookies.set(name, value);
        }
        return response;
    }
    async logIn(): Promise<void> {
        const response = await this.fetch('/login', { method: 'POST', body: JSON.stringify({ password: TOKEN }), headers: { origin: this.server.http } });
        assert.strictEqual(response.status, 200, await response.text());
    }
    async open(name: string): Promise<{ pid: string; socket: Socket }> {
        const page = await this.fetch(`/apps/${name}/`);
        const text = await page.text();
        assert.strictEqual(page.status, 200, text);
        const socket = new Socket(`${this.server.ws}/apps/${name}/websocket/`, { cookie: this.cookie, origin: this.server.http });
        await socket.opened;
        socket.send({ method: 'init', data: { text: 'hello', '.clientdata_output_said_hidden': false } });
        await socket.waitFor((frame) => frame.config !== undefined, 'the config');
        return { pid: /process (\d+)/.exec(text)![1], socket };
    }
}
const hosted = (server: Themisto, name: string) => server.json(`/hosting/apps/${name}`);
async function until(what: string, check: () => Promise<boolean>, ms = 20_000): Promise<void> {
    for (const end = Date.now() + ms; Date.now() < end; await pause(100)) if (await check()) return;
    assert.fail(what);
}

test('what is not an app is refused at the start', { skip }, () => {
    const start = (path: string) => spawnSync(THEMISTO, ['--apps', path], { env: { ...process.env, JOVIAN_SUPERVISOR_TOKEN: TOKEN }, encoding: 'utf8', timeout: 20_000 });
    const folder = temporaryFolder();
    writeFileSync(join(folder, 'apps.json'), '{"a": {"appDir": "nowhere"}}');
    for (const [path, why] of [[join(folder, 'none'), /neither a folder nor a file/], [join(folder, 'apps.json'), /the app "a": there is no app.R/]] as const) {
        const result = start(path);
        assert.strictEqual(result.status, 1);
        assert.match(result.stderr, why);
    }
});

test('a folder of apps', { skip, timeout: 95_000 }, async (t: TestContext) => {
    const folder = temporaryFolder();
    app(folder, 'demo');
    app(folder, 'broken', 'stop("no such thing")');
    mkdirSync(join(folder, 'not-an-app'));
    const server = await Themisto.start(['--apps', folder, '--max-sessions', '1']);
    t.after(() => server.stop());
    const visitor = new Visitor(server);

    await t.test('a login is for the apps alone', async () => {
        const toLogin = await visitor.fetch('/apps/demo/');
        assert.deepStrictEqual([toLogin.status, toLogin.headers.get('location')], [302, '/login?next=%2fapps%2fdemo%2f']);
        assert.strictEqual((await hosted(server, 'demo')).processes.length, 0, 'nobody was let in: nothing was started');
        await visitor.logIn();
        assert.match(await (await visitor.fetch('/')).text(), /href="apps\/broken\/">broken<.*href="apps\/demo\/">demo</);
        for (const path of ['/sessions', '/hosting/apps', '/kernelspecs', '/runtimes/r']) assert.strictEqual((await visitor.fetch(path)).status, 401, path);
        assert.strictEqual((await visitor.fetch('/sessions', { method: 'POST', body: '{}', headers: { origin: server.http } })).status, 401);
        await assert.rejects(new Socket(`${server.ws}/sessions/x/messages`, { cookie: visitor.cookie, origin: server.http }).opened);
        // nor from another site's page
        assert.strictEqual((await visitor.fetch('/apps/demo/echo', { method: 'POST', body: 'x', headers: { origin: 'https://elsewhere.example' } })).status, 403);
    });

    let first!: { pid: string; socket: Socket };
    await t.test('started on the first visit; a page, its files and its WebSocket', async () => {
        const slash = await visitor.fetch('/apps/demo?a=1');
        assert.deepStrictEqual([slash.status, slash.headers.get('location')], [302, '/apps/demo/?a=1']);
        first = await visitor.open('demo');
        await first.socket.waitFor((frame) => frame.values?.said === 'heard hello', 'the output');
        first.socket.send({ method: 'update', data: { text: 'é — 你好' } });
        await first.socket.waitFor((frame) => frame.values?.said === 'heard é — 你好', 'the changed output');
        const page = await (await visitor.fetch('/apps/demo/')).text();
        for (const [, file] of page.matchAll(/(?:src|href)="([^":]+\.(?:js|css))"/g)) {
            const answer = await visitor.fetch(`/apps/demo/${file}`);
            assert.strictEqual(answer.status, 200, file);
            assert.ok((await answer.arrayBuffer()).byteLength > 0, file);
        }
        const [process] = (await hosted(server, 'demo')).processes;
        assert.deepStrictEqual([process.state, process.connections], ['ready', 1]);
        const session = await server.json(`/sessions/${process.sessionId}`);
        assert.strictEqual(session.app, 'demo');
        assert.match(JSON.stringify(await server.json(`/sessions/${process.sessionId}/history`)), /app is starting/);
        const own = await server.createR(); // an app is no user's session: --max-sessions 1 leaves room for this one
        await server.json(`/sessions/${own.sessionId}`, 'DELETE');
    });

    await t.test('requests of every kind, as they are', async () => {
        const origin = { origin: server.http };
        const { createHash, randomBytes } = await import('node:crypto');
        const bytes = randomBytes(2_000_000);
        const md5 = createHash('md5').update(bytes).digest('hex');
        const hasMd5 = spawnSync(rscript, ['-e', 'cat("bytes" %in% names(formals(tools::md5sum)))'], { encoding: 'utf8' }).stdout.endsWith('TRUE');
        if (hasMd5) {
            const type = 'application/octet-stream';
            const echo = await (await visitor.fetch('/apps/demo/echo', { method: 'POST', body: bytes, headers: { ...origin, 'content-type': type } })).text();
            assert.strictEqual(echo, `POST 2000000 ${type} ${md5}`);
            // a form's parts are not taken apart on the way
            const form = '--b\r\nContent-Disposition: form-data; name="f"; filename="a.txt"\r\n\r\nhello\r\n--b--\r\n';
            const parts = await (await visitor.fetch('/apps/demo/echo', { method: 'POST', body: form, headers: { ...origin, 'content-type': 'multipart/form-data; boundary=b' } })).text();
            assert.strictEqual(parts, `POST ${form.length} multipart/form-data; boundary=b ${createHash('md5').update(form).digest('hex')}`);
            assert.match(await (await visitor.fetch('/apps/demo/echo', { method: 'DELETE', headers: origin })).text(), /^DELETE 0 /);
        }
        const big = Buffer.from(await (await visitor.fetch('/apps/demo/big')).arrayBuffer());
        assert.ok(big.length === 3_000_000 && big.every((byte, i) => byte === i % 256));
        const part = await visitor.fetch('/apps/demo/big', { headers: { range: 'bytes=0-9' } });
        assert.deepStrictEqual([part.status, (await part.arrayBuffer()).byteLength], [200, 3_000_000], 'the app does not know ranges, and that is its business');
        const away = await visitor.fetch('/apps/demo/away');
        assert.deepStrictEqual([away.status, away.headers.get('location')], [302, '/apps/demo/there?x=1']);
        const none = await visitor.fetch('/apps/demo/none');
        assert.deepStrictEqual([none.status, await none.text()], [404, 'not this one']);
        assert.strictEqual((await visitor.fetch('/apps/nope/')).status, 404);
    });

    await t.test('the app is not given what lets a visitor in', async () => {
        const answer = await server.fetch(`/apps/demo/headers?a=1&token=${TOKEN}&token=theirs`, { headers: { cookie: `${visitor.cookie}; mine=1` } });
        const said = await answer.text();
        assert.ok(!said.includes(TOKEN) && !said.includes('themisto-'), said);
        const headers = JSON.parse(said);
        assert.deepStrictEqual([headers.HTTP_COOKIE, headers.QUERY_STRING], ['mine=1', '?a=1&token=theirs']);
        assert.deepStrictEqual([headers.HTTP_X_FORWARDED_PREFIX, headers.HTTP_X_FORWARDED_HOST], ['/apps/demo', new URL(server.http).host]);
    });

    await t.test('one that ends under its visitors is started again', async () => {
        first.socket.send({ method: 'update', data: { crash: 1 } });
        await first.socket.closed;
        const again = (why: RegExp) => async () => {
            const { processes, lastEnd } = await hosted(server, 'demo');
            return why.test(lastEnd?.error) && processes[0]?.state === 'ready';
        };
        await until('it is there again', again(/R process ended/));
        const second = await visitor.open('demo');
        assert.notStrictEqual(second.pid, first.pid);
        second.socket.send({ method: 'update', data: { stop: 1 } });
        await second.socket.closed;
        await until('and again', again(/the app gave up/));
    });

    await t.test('one that does not start says so to its owner, not to its visitors', async () => {
        const page = await visitor.fetch('/apps/broken/');
        const text = await page.text();
        assert.strictEqual(page.status, 503);
        assert.ok(/could not be started/.test(text) && !/no such thing/.test(text), text);
        assert.match((await hosted(server, 'broken')).lastEnd.error, /no such thing/);
        // and is not tried again with every click
        for (let i = 0; i < 5; i++) await visitor.fetch('/apps/broken/');
        await until('no session of it is left', async () => !(await server.json('/sessions')).sessions.some((one: any) => one.app === 'broken'));
    });

    await t.test('restarted when asked, by request or restart.txt; apps come and go with their folders', async () => {
        const pidOf = async () => (await server.json(`/sessions/${(await hosted(server, 'demo')).processes[0].sessionId}`)).pid;
        await visitor.fetch('/apps/demo/');
        const before = await pidOf();
        await server.json('/hosting/apps/demo/restart', 'POST');
        await visitor.fetch('/apps/demo/');
        const after = await pidOf();
        assert.notStrictEqual(after, before);
        writeFileSync(join(folder, 'demo', 'restart.txt'), '');
        await until('its process is gone', async () => (await hosted(server, 'demo')).processes.length === 0);
        await visitor.fetch('/apps/demo/');
        assert.notStrictEqual(await pidOf(), after);

        app(folder, 'late');
        await until('the new one is served', async () => (await visitor.fetch('/apps/late/')).status === 200);
        rmSync(join(folder, 'broken'), { recursive: true });
        await until('the removed one is not', async () => (await visitor.fetch('/apps/broken/')).status === 404);
    });
});

test('apps by definition: processes, visitors who need not log in, idle ones, an app added while it runs', { skip, timeout: 95_000 }, async (t: TestContext) => {
    const folder = temporaryFolder();
    app(folder, 'demo');
    writeFileSync(join(folder, 'apps.json'), JSON.stringify({ open: { appDir: 'demo', public: true, processes: 2, connectionsPerProcess: 1, env: { APP_TEXT: "it's set" } }, warm: { appDir: 'demo', minProcesses: 1 } }));
    const server = await Themisto.start(['--apps', join(folder, 'apps.json'), '--max-running-seconds', '2', '--base-url', '/r/']);
    t.after(() => server.stop());
    const under = (visitor: Visitor) => {
        const { fetch } = visitor;
        visitor.fetch = (path, init) => fetch.call(visitor, `/r${path}`, init);
        return visitor;
    };
    const about = (name: string) => server.json(`/r/hosting/apps/${name}`);

    const page = async (visitor: Visitor) => {
        const answer = await visitor.fetch('/apps/open/');
        assert.strictEqual(answer.status, 200);
        return /process (\d+)it&#39;s set|process (\d+)\s*it's set/.exec(await answer.text())!.slice(1).find(Boolean)!;
    };
    const connect = async (visitor: Visitor) => {
        const socket = new Socket(`${server.ws}/r/apps/open/websocket/`, { cookie: visitor.cookie, origin: server.http });
        await socket.opened;
        socket.send({ method: 'init', data: {} });
        await socket.waitFor((frame) => frame.config !== undefined);
        return socket;
    };

    await t.test('one is there before anybody comes', async () => {
        await until('it is ready', async () => (await about('warm')).processes[0]?.state === 'ready');
        assert.strictEqual((await about('open')).processes.length, 0);
        assert.strictEqual((await under(new Visitor(server)).fetch('/apps/warm/')).status, 302, 'to the login');
    });

    await t.test('a full process has the next visitor sent to another, and who is there stays', async () => {
        const [one, two] = [under(new Visitor(server)), under(new Visitor(server))];
        const pid = await page(one);
        const socket = await connect(one);
        await page(two); // may well be the first one still: the second is on its way
        await until('there are two', async () => (await about('open')).processes.filter((p: any) => p.state === 'ready').length === 2);
        const three = under(new Visitor(server));
        assert.notStrictEqual(await page(three), pid);
        const other = await connect(three);
        for (let i = 0; i < 3; i++) assert.strictEqual(await page(one), pid);
        // longer than --max-running-seconds: that is for code
        await pause(4500);
        assert.strictEqual(await page(one), pid);
        await Promise.all([socket.close(), other.close()]);
        await until('nobody is there', async () => (await about('open')).processes.every((p: any) => p.connections === 0));
    });

    const put = (name: string, body: object) => server.fetch(`/r/hosting/apps/${name}`, { method: 'PUT', body: JSON.stringify(body) });

    await t.test('one that nobody visits is stopped, as it wants to be, and starts again when somebody does', async () => {
        const appDir = app(folder, 'idle', 'library(shiny); onStop(function() file.create("stopped.txt")); shinyApp(fluidPage(Sys.getpid()), function(input, output) {})');
        assert.strictEqual((await put('idle', { appDir, public: true, idleMinutes: 0.02 })).status, 200);
        const visitor = under(new Visitor(server));
        assert.strictEqual((await visitor.fetch('/apps/idle/')).status, 200);
        await until('it is stopped', async () => (await about('idle')).processes.length === 0);
        await until('its session is gone', async () => !(await server.json('/r/sessions')).sessions.some((one: any) => one.app === 'idle'));
        assert.ok(existsSync(join(appDir, 'stopped.txt')), 'onStop() ran');
        assert.strictEqual((await about('idle')).lastEnd, undefined, 'it did not end by itself');
        assert.strictEqual((await visitor.fetch('/apps/idle/')).status, 200);
    });

    await t.test('put, replaced and removed', async () => {
        assert.strictEqual((await put('more', { appDir: join(folder, 'nowhere') })).status, 400);
        assert.strictEqual((await put('a%20b', { appDir: join(folder, 'demo') })).status, 400);
        assert.strictEqual((await put('more', { appDir: join(folder, 'demo'), public: true, processes: 'many' })).status, 400);
        assert.strictEqual((await put('more', { appDir: join(folder, 'demo'), public: true })).status, 200);
        const visitor = under(new Visitor(server));
        assert.strictEqual((await visitor.fetch('/apps/more/')).status, 200);
        assert.strictEqual((await put('more', { appDir: join(folder, 'demo') })).status, 200);
        assert.strictEqual((await visitor.fetch('/apps/more/')).status, 302, 'it is not public any more');
        await server.json('/r/hosting/apps/more', 'DELETE');
        assert.strictEqual((await server.fetch('/r/apps/more/')).status, 404);
        await until('its session is gone', async () => !(await server.json('/r/sessions')).sessions.some((one: any) => one.app === 'more'));
    });

    await t.test('an address written to get around the checks does not', async () => {
        const raw = (path: string) => new Promise<number>((resolve, reject) => {
            const url = new URL(server.http);
            request({ host: url.hostname, port: url.port, path }, (response) => {
                response.resume();
                resolve(response.statusCode!);
            }).on('error', reject).end();
        });
        for (const path of ['/r/apps/open/../../sessions', '/r/apps/../sessions', '/r/apps/open/..%2f..%2fsessions', '/r/apps/warm/', '/r/%61pps/warm/', '/r/apps/open%2f..%2fwarm/']) {
            const status = await raw(path);
            assert.ok([302, 401, 404].includes(status) || path.includes('open/..'), `${path}: ${status}`);
        }
        const answer = await under(new Visitor(server)).fetch('/apps/open/..%2f..%2fsessions');
        assert.ok(!(await answer.text()).includes('sessionId'));
    });
});
