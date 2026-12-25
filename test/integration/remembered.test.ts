// What Themisto remembers: the list of variables, for as long as it is right, and histories, on disk.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { canRun, Socket, temporaryFolder, Themisto, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const pause = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
const valueOf = (list: any[], name: string) => list.find((one) => one.name === name)?.summary;

/** Asks for the variables, and says whether the kernel was asked (it then reports that it is busy). */
async function listing(server: Themisto, socket: Socket, base: string): Promise<{ list: any[]; asked: boolean }> {
    await pause(100); // what was going on has been reported
    const before = socket.frames.length;
    const list = await server.json(`${base}/variables`);
    await pause(100);
    return { list, asked: socket.frames.slice(before).some((frame) => frame.msg_type === 'status') };
}

test('the list of variables is remembered until something may have changed it', { skip }, async (t) => {
    const server = await Themisto.start(['--jupyter', '--root-dir', temporaryFolder()]);
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const base = `/sessions/${sessionId}`;
    const socket = new Socket(`${server.ws}${base}/messages?token=${TOKEN}`);
    await socket.waitFor((frame) => frame.type === 'ready');
    const run = (code: string) => server.json(`${base}/execute`, 'POST', { code });
    const look = () => listing(server, socket, base);

    await run('x <- 1');
    const first = await look();
    assert.deepStrictEqual([first.asked, /1/.test(valueOf(first.list, 'x'))], [true, true]);
    const second = await look();
    assert.deepStrictEqual(second, { list: first.list, asked: false });
    // completion and the like run none of the user's code
    socket.send({ type: 'request', id: 'c', msgType: 'complete_request', content: { code: 'x', cursor_pos: 1 } });
    await socket.waitFor((frame) => frame.parent_msg_id === 'c' && frame.msg_type === 'complete_reply');
    assert.strictEqual((await look()).asked, false);

    await t.test('a cell, a method of hera\'s, a comm message or a restart: asked again', async () => {
        await run('x <- 2');
        const changed = await look();
        assert.deepStrictEqual([changed.asked, /2/.test(valueOf(changed.list, 'x'))], [true, true]);
        assert.strictEqual((await look()).asked, false);
        await server.json(`${base}/r/is_installed`, 'POST', { packages: ['stats'] });
        assert.strictEqual((await look()).asked, true);
        socket.send({ type: 'request', id: 'm', msgType: 'comm_open', content: { comm_id: 'a', target_name: 'none', data: {} } });
        await pause(100);
        assert.strictEqual((await look()).asked, true);
    });

    await t.test('a client of the Jupyter API, whose code is not in the queue', async () => {
        const jupyter = new Socket(`${server.ws}/api/kernels/${sessionId}/channels?token=${TOKEN}`);
        await jupyter.opened;
        for (let i = 10; i < 30; i++) {
            jupyter.request('execute_request', { code: `x <- ${i}`, silent: false, store_history: true, user_expressions: {}, allow_stdin: false, stop_on_error: false }, `j${i}`);
            await jupyter.finished(`j${i}`);
            assert.match(valueOf(await server.json(`${base}/variables`), 'x'), new RegExp(`${i}`));
        }
        await jupyter.close();
    });

    await t.test('asked while a cell fails that stops what waits behind it: answered all the same', async () => {
        const jupyter = new Socket(`${server.ws}/api/kernels/${sessionId}/channels?token=${TOKEN}`);
        await jupyter.opened;
        const code = (value: number) => `x <- ${value}; d <- data.frame(a = 1:3); Sys.sleep(0.4); stop("no")`;
        // a Jupyter client's cell, where the kernel aborts the question
        jupyter.request('execute_request', { code: code(41), silent: false, store_history: true, user_expressions: {}, allow_stdin: false, stop_on_error: true }, 'fails');
        await jupyter.waitFor((frame) => frame.header?.msg_type === 'execute_input' && frame.parent_header.msg_id === 'fails');
        assert.match(valueOf(await server.json(`${base}/variables`), 'x'), /41/);
        await jupyter.close();

        // one of ours, where the queue does; code that waits is still skipped
        socket.send({ type: 'execute', id: 'ours', code: code(42), options: { stopOnError: true } });
        await socket.waitFor((frame) => frame.msg_type === 'execute_input' && frame.parent_msg_id === 'ours');
        socket.send({ type: 'execute', id: 'behind', code: 'x <- 43' });
        const [list, table] = await Promise.all([server.json(`${base}/variables`), server.fetch(`${base}/table?name=d`)]);
        assert.match(valueOf(list, 'x'), /42/);
        assert.strictEqual(table.status, 200, await table.text());
        const behind = await socket.waitFor((frame) => frame.type === 'executed' && frame.id === 'behind');
        assert.strictEqual(behind.status, 'aborted');
    });

    await t.test('callbacks that run while R is idle: never remembered', async (t2) => {
        const has = await server.json(`${base}/r/is_installed`, 'POST', { packages: ['later'] });
        if (!has[0].installed) return t2.skip('later is not installed');
        await run('x <- 100; invisible(later::later(function() x <<- 200, 0.5))');
        assert.match(valueOf((await look()).list, 'x'), /100/);
        await pause(700);
        assert.match(valueOf((await look()).list, 'x'), /200/);
        await server.json(`${base}/restart`, 'POST', {});
        assert.deepStrictEqual((await look()).list, []);
    });
    await socket.close();
});

test('the same for Python: a thread or a task of asyncio\'s may change them', { skip }, async (t) => {
    if (!existsSync(join(dirname(THEMISTO), process.platform === 'win32' ? 'carpo.exe' : 'carpo'))) return t.skip('carpo is not built');
    const server = await Themisto.start();
    t.after(() => server.stop());
    if (!(await server.json('/runtimes/python')).chosen?.usable) return t.skip('no Python');
    const { sessionId } = await server.json('/sessions', 'POST', { kernelType: 'python' });
    const base = `/sessions/${sessionId}`;
    const socket = new Socket(`${server.ws}${base}/messages?token=${TOKEN}`);
    await socket.waitFor((frame) => frame.type === 'ready');
    const run = (code: string) => server.json(`${base}/execute`, 'POST', { code });
    const look = () => listing(server, socket, base);

    await run('x = 1');
    assert.deepStrictEqual([(await look()).asked, (await look()).asked], [true, false]);
    for (const [name, code] of [
        ['thread', 'import threading, time\ndef later():\n    global x\n    time.sleep(0.6)\n    x = 22\nthreading.Thread(target=later).start()'],
        ['task', 'import asyncio\nasync def soon():\n    global x\n    await asyncio.sleep(0.6)\n    x = 33\n_ = asyncio.get_event_loop().create_task(soon())']
    ]) {
        const { status, error } = await run(code);
        assert.strictEqual(status, 'ok', error);
        const before = valueOf((await look()).list, 'x');
        await pause(900);
        assert.notStrictEqual(valueOf((await look()).list, 'x'), before, name);
        assert.strictEqual((await look()).asked, false, `${name}: over, so remembered again`);
    }
    await socket.close();
});

test('histories on disk outlive Themisto', { skip }, async (t) => {
    const folder = join(temporaryFolder(), 'histories');
    const args = ['--history-dir', folder];
    let server = await Themisto.start(args);
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const { sessionId: unused } = await server.createR();
    const run = (code: string, id: string) => server.json(`/sessions/${sessionId}/execute`, 'POST', { code, id });
    await run('cat("h\\u00e9llo"); 1 + 1', 'one "quoted"');
    await run('stop("bad")', 'two');
    await server.json(`/sessions/${sessionId}/restart`, 'POST', {});
    await run('x <- 3', 'three');
    const live = await server.json(`/sessions/${sessionId}/history`);
    assert.strictEqual(live.length, 3);
    assert.deepStrictEqual(await server.json(`/history/${sessionId}`), live);
    const listed = (await server.json('/history')).sessions;
    assert.deepStrictEqual(listed.map((one: any) => [one.sessionId, one.kernelType, one.running]), [[sessionId, 'r', true]], 'a session that ran nothing has none');
    assert.strictEqual((await server.fetch(`/history/${sessionId}`, { method: 'DELETE' })).status, 409);
    // one that is still running when Themisto ends
    await server.json(`/sessions/${sessionId}/jobs`, 'POST', { code: 'cat("began"); Sys.sleep(30)', id: 'cut' });
    await pause(400);
    await server.stop();

    server = await Themisto.start(args);
    const kept = await server.json(`/history/${sessionId}`);
    assert.deepStrictEqual(kept.slice(0, 3), live);
    assert.deepStrictEqual([kept.length, kept[3].id, kept[3].code], [4, 'cut', 'cat("began"); Sys.sleep(30)']);
    assert.match(JSON.stringify(kept[3].messages), /began/);
    assert.strictEqual((await server.json('/history')).sessions[0].running, false);
    for (const id of [unused, '..%2F..%2Fpackage', 'none']) assert.strictEqual((await server.fetch(`/history/${id}`)).status, 404, id);
    assert.match(readFileSync(join(folder, `${sessionId}.jsonl`), 'utf8').split('\n')[0], /^\{"session":/);
    await server.json(`/history/${sessionId}`, 'DELETE');
    assert.deepStrictEqual(readdirSync(folder), []);
    await server.stop();

    server = await Themisto.start();
    assert.strictEqual((await server.fetch('/history')).status, 404);
});
