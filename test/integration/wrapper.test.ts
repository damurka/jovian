// What a client in any language relies on (site/pages/guides/writing-a-wrapper.md), with nothing but frames and HTTP: Themisto
// queues, times, interrupts, remembers and starts apps itself. And the same through lib.
import { test } from 'node:test';
import { spawnSync } from 'node:child_process';
import * as assert from 'node:assert';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { SessionManager, type Session } from '../../dist/lib/index.js';
import { canRun, R_HOME, Socket, temporaryFolder, Themisto, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const execute = (id: string, code: string, options = {}) => ({ type: 'execute', id, code, options });
const about = (type: string, id: string) => (frame: any) => frame.type === type && frame.id === id;

test('a client with nothing but frames', { skip }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    const attach = async (sessionId: string) => {
        const socket = new Socket(`${server.ws}/sessions/${sessionId}/messages?token=${TOKEN}`);
        await socket.waitFor((frame) => frame.type === 'ready');
        return socket;
    };
    const { sessionId } = await server.createR();
    const [a, b] = await Promise.all([attach(sessionId), attach(sessionId)]);
    const ended = (socket: Socket, id: string) => socket.waitFor(about('executed', id), `the end of ${id}`);

    await t.test('two clients share one queue, and each is told how its own ended', async () => {
        a.send(execute('a1', 'Sys.sleep(0.5); x <- 1'));
        a.send({ type: 'ask', id: 'vars', what: 'variables' });
        a.send(execute('a2', 'x <- x + 1; x', { userExpressions: { y: 'x * 2' } }));
        await a.waitFor((frame) => frame.parent_msg_id === 'a1');
        // (nothing says which of two connections is read first: a's are in the queue by then, and a1 is still running)
        await new Promise((resolve) => setTimeout(resolve, 200));
        b.send(execute('b1', 'cat(x)'));
        const second = await ended(a, 'a2');
        assert.strictEqual(second.status, 'ok');
        assert.strictEqual(second.userExpressions.y.data['text/plain'].includes('4'), true);
        assert.strictEqual((await ended(b, 'b1')).status, 'ok');
        assert.strictEqual(b.output('b1'), '2');
        // in its place between the two: x is there, and still 1
        const { result } = await a.waitFor(about('answer', 'vars'));
        assert.match(JSON.stringify(result.find((v: any) => v.name === 'x')), /1/);
        assert.ok(!b.frames.some((frame) => frame.type === 'answer' || about('executed', 'a1')(frame)));
        // everything it printed came first
        const output = b.frames.findIndex((frame) => frame.msg_type === 'stream' && frame.parent_msg_id === 'b1');
        assert.ok(output < b.frames.findIndex(about('executed', 'b1')));
    });

    await t.test('a timeout interrupts, a failure with stopOnError aborts, and the next goes on', async () => {
        a.send(execute('slow', 'Sys.sleep(30)', { timeout: 400 }));
        a.send(execute('bad', 'stop("no")', { stopOnError: true }));
        a.send(execute('never', 'cat("ran")'));
        const slow = await ended(a, 'slow');
        assert.deepStrictEqual([slow.status, slow.error], ['timeout', 'Execution timed out after 400ms (the kernel was interrupted)']);
        const bad = await ended(a, 'bad');
        assert.strictEqual(bad.status, 'error');
        assert.match(bad.error, /no/);
        assert.strictEqual((await ended(a, 'never')).status, 'aborted');
        assert.strictEqual(a.output('never'), '');
        a.send(execute('next', '1'));
        assert.strictEqual((await ended(a, 'next')).status, 'ok');
    });

    await t.test('what cannot be asked is answered so', async () => {
        a.send({ type: 'ask', id: 'q1', what: 'weather' });
        a.send({ type: 'ask', id: 'q2', what: 'table', args: { name: 'no_such_table' } });
        a.send({ type: 'ask', id: 'q3', what: 'shiny', args: {} });
        assert.match((await a.waitFor(about('answer', 'q1'))).error, /weather/);
        assert.ok((await a.waitFor(about('answer', 'q2'))).error);
        assert.match((await a.waitFor(about('answer', 'q3'))).error, /appDir/);
    });

    await t.test('what ends while its client is away is told to the next, and the history has it all', async () => {
        b.send(execute('left', 'Sys.sleep(1); cat("done")'));
        b.send(execute('behind', 'cat("too")'));
        await b.waitFor((frame) => frame.parent_msg_id === 'left');
        await Promise.all([a.close(), b.close()]);
        await new Promise((resolve) => setTimeout(resolve, 1800));
        const later = await attach(sessionId);
        assert.strictEqual((await ended(later, 'left')).status, 'ok');
        assert.strictEqual((await ended(later, 'behind')).status, 'ok');
        const history = await server.json(`/sessions/${sessionId}/history`);
        assert.ok(history.some((entry: any) => entry.id === 'a2' && entry.code.startsWith('x <- x + 1')));
        const left = history.find((entry: any) => entry.id === 'left');
        assert.ok(left.messages.some((message: any) => message.msg_type === 'stream' && message.content.text === 'done'));
        later.send({ type: 'ask', id: 'h', what: 'history' });
        assert.strictEqual((await later.waitFor(about('answer', 'h'))).result.length, history.length);
        // and stays over a restart
        await server.json(`/sessions/${sessionId}/restart`, 'POST', {});
        assert.strictEqual((await server.json(`/sessions/${sessionId}/history`)).length, history.length);
        later.send(execute('again', 'cat(exists("x"))'));
        assert.strictEqual((await ended(later, 'again')).status, 'ok');
        await later.close();
    });
});

test('lib: a process can end right after stop() and stopAll()', { skip }, async (t) => {
    // Node on Windows aborts when it ends with a socket still closing
    for (const last of ['await session.stop()', 'await manager.stopAll()']) {
        await t.test(last, () => {
            const script = `import { SessionManager } from ${JSON.stringify(new URL('../../dist/lib/index.js', import.meta.url).href)};
                const manager = new SessionManager({ busyHelper: false, logLevel: 'silent' });
                const session = await manager.createSession({ rHome: ${JSON.stringify(R_HOME)} });
                ${last}; process.exit(7);`;
            const { status, stderr } = spawnSync(process.execPath, ['--input-type=module', '-e', script], { encoding: 'utf8', timeout: 30_000 });
            assert.strictEqual(status, 7, stderr);
        });
    }
});

test('lib: a runtime that was not named, and a Shiny app', { skip }, async (t) => {
    const manager = new SessionManager({ busyHelper: false, logLevel: 'silent' });
    t.after(() => manager.stopAll());
    let session!: Session;

    await t.test('the session says which R the supervisor found', async () => {
        session = await manager.createSession({ workingDirectory: temporaryFolder() });
        assert.ok(session.options.rHome, JSON.stringify(session.options));
        assert.strictEqual(session.options.kernelType, 'r');
        session.on('error', () => { });
    });

    await t.test('createShiny(): there once it resolves, and done when it is interrupted', async (t2) => {
        const has = await session.r!.packagesInstalled(['shiny']);
        if (!has[0].installed) return t2.skip(`shiny is not installed in ${R_HOME}`);
        const appDir = temporaryFolder();
        writeFileSync(join(appDir, 'app.R'), 'library(shiny)\nshinyApp(fluidPage(Sys.getenv("APP_TEXT")), function(input, output) {})\n');

        const app = await session.r!.createShiny({ appDir, env: { APP_TEXT: "it's here" }, readyTimeout: 60_000 });
        assert.strictEqual(app.url, `http://127.0.0.1:${app.port}`);
        assert.match(await (await fetch(app.url)).text(), /it(&#39;|')s here/);
        const waiting = session.execute('1 + 1');
        assert.strictEqual(await session.interrupt(), true);
        await app.done;
        assert.strictEqual((await waiting).success, true, 'what waited behind the app runs');

        const missing = session.r!.createShiny({ appDir: join(appDir, 'nowhere'), readyTimeout: 60_000 });
        await assert.rejects(missing, /Shiny app exited before it started listening \(status: error\)/);
        assert.strictEqual((await session.execute('2')).success, true);
    });
});
