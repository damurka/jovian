// Several clients on one kernel, what a client missed, and kernels found by name.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { get } from 'node:http';
import type { Socket as Connection } from 'node:net';
import { join } from 'node:path';
import { SessionManager } from '../../dist/lib/index.js';
import { canRun, jupyterPath, R_HOME, Socket, temporaryFolder, Themisto, themistoAlone, TOKEN } from './themisto.ts';

const execute = (id: string, code: string) => ({ type: 'execute', id, code, options: {} });
const reply = (id: string) => (frame: any) => frame.msg_type === 'execute_reply' && frame.parent_msg_id === id;

test('sharing kernels', { skip: !canRun && 'themisto, elara or R is missing' }, async (t) => {
    const kernels = jupyterPath();
    const ends = join(kernels, 'ends');
    mkdirSync(join(kernels, 'kernels', 'test-ends'));
    writeFileSync(join(kernels, 'kernels', 'test-ends', 'kernel.json'), JSON.stringify({
        argv: [process.execPath, '-e', `fs.appendFileSync(${JSON.stringify(ends)}, 'x'); process.exit(3)`, '{connection_file}'], display_name: 'Ends', language: 'R'
    }));
    const server = await Themisto.start([], { JUPYTER_PATH: kernels });
    const attach = async (id: string) => {
        const socket = new Socket(`${server.ws}/sessions/${id}/messages?token=${TOKEN}`);
        await socket.waitFor((frame) => frame.type === 'ready', 'ready');
        return socket;
    };
    t.after(() => server.stop());

    await t.test('both clients see the output; only the one that ran the code gets its reply', async () => {
        const { sessionId } = await server.createR();
        const [a, b] = await Promise.all([attach(sessionId), attach(sessionId)]);
        a.send(execute('from-a', 'x <- 41; cat("hello\\n")'));
        await a.finished('from-a');
        b.send(execute('from-b', 'cat(x + 1)'));
        await b.finished('from-b');
        await a.waitFor((frame) => frame.parent_msg_id === 'from-b' && frame.content?.execution_state === 'idle');
        assert.strictEqual(a.output('from-a'), 'hello\n');
        assert.strictEqual(b.output('from-a'), 'hello\n');
        assert.strictEqual(a.output('from-b'), '42');
        assert.ok(!b.frames.some(reply('from-a')) && !a.frames.some(reply('from-b')));
        assert.strictEqual((await server.json(`/sessions/${sessionId}`)).connections, 2);
        await Promise.all([a.close(), b.close()]);
    });

    await t.test('output while nobody is connected is given to the next client', async () => {
        const { sessionId } = await server.createR();
        const first = await attach(sessionId);
        first.send(execute('long', 'cat("before\\n"); Sys.sleep(1); cat("after\\n")'));
        await first.waitFor((frame) => frame.msg_type === 'stream');
        await first.close();
        await new Promise((resolve) => setTimeout(resolve, 1500));
        const second = await attach(sessionId);
        await second.finished('long');
        assert.ok(second.frames[0].replayed > 0);
        assert.match(second.output('long'), /after/);
        await second.close();
    });

    await t.test('a restart by one client is told to the other, which goes on with the new kernel', async () => {
        const { sessionId } = await server.createR();
        const a = await attach(sessionId);
        a.send(execute('1', 'x <- 1'));
        await a.finished('1');
        const restart = server.json(`/sessions/${sessionId}/restart`, 'POST', {}).then(() => true);
        // Meanwhile it is still there, for a list as for a client that connects.
        const states: string[] = [];
        const late: Socket[] = [];
        while (!(await Promise.race([restart, new Promise<false>((resolve) => setTimeout(() => resolve(false), 40))]))) {
            states.push((await server.fetch(`/sessions/${sessionId}`)).status === 200 ? 'there' : 'gone');
            if (late.length < 3) late.push(await attach(sessionId));
        }
        assert.ok(states.length > 0 && !states.includes('gone'), states.join());
        // Who came while it restarted is told; the last may have come just after, and finds the new kernel.
        for (const [index, socket] of late.entries()) {
            if (index < late.length - 1) await socket.waitFor((frame) => frame.type === 'kernelRestarted');
            socket.send(execute(`late${index}`, 'cat(exists("x"))'));
            await socket.finished(`late${index}`);
            assert.strictEqual(socket.output(`late${index}`), 'FALSE');
        }
        await Promise.all(late.map((socket) => socket.close()));
        await a.waitFor((frame) => frame.type === 'kernelRestarted', 'kernelRestarted');
        a.send(execute('2', 'cat(exists("x"))'));
        await a.finished('2');
        assert.strictEqual(a.output('2'), 'FALSE');
        await server.fetch(`/sessions/${sessionId}`, { method: 'DELETE' });
        assert.match((await a.waitFor((frame) => frame.type === 'kernelExit')).reason, /stopped/);
        assert.strictEqual((await a.closed).code, 1000);
    });

    await t.test('an installed kernel can ask for input from its first cell on', async () => {
        // (its channels connect one by one while it starts: one session in four used to wait for ever)
        await Promise.all(Array.from({ length: 12 }, async () => {
            const { sessionId } = await server.json('/sessions', 'POST', { kernelName: 'test-r' });
            const a = await attach(sessionId);
            a.send({ ...execute('1', 'cat(readline("name? "))'), options: { allowStdin: true } });
            await a.waitFor((frame) => frame.msg_type === 'input_request', 'input_request');
            a.send({ type: 'inputReply', value: 'Ada' });
            await a.finished('1');
            assert.match(a.output('1'), /Ada/);
            await server.fetch(`/sessions/${sessionId}`, { method: 'DELETE' });
        }));
    });

    await t.test('an installed kernel that ends while it starts is tried again, then an error', async () => {
        const answer = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelName: 'test-ends' }) });
        assert.strictEqual(answer.status, 500);
        assert.match((await answer.json() as { error: string }).error, /ended while it was starting.*code (0x)?3/);
        assert.strictEqual(readFileSync(ends, 'utf8'), 'xxx');
    });

    await t.test('another program\'s kernel on the ports chosen for one is not taken for it', async () => {
        const { argv, env } = JSON.parse(readFileSync(join(kernels, 'kernels', 'test-r', 'kernel.json'), 'utf8')) as { argv: string[]; env: object };
        const began = join(kernels, 'began');
        // the first time, a kernel with another key has the ports, and the one started ends a little later
        const script = `
            const file = process.argv[1], first = !fs.existsSync(${JSON.stringify(began)});
            fs.appendFileSync(${JSON.stringify(began)}, 'x');
            if (first) fs.writeFileSync(file + '.other', JSON.stringify({ ...JSON.parse(fs.readFileSync(file)), key: 'another' }));
            const kernel = child_process.spawn(${JSON.stringify(argv[0])}, ${JSON.stringify(argv.slice(1))}.map((arg) => arg === 'FILE' ? file + (first ? '.other' : '') : arg), { stdio: 'inherit' });
            kernel.on('exit', () => { if (first) fs.rmSync(file + '.other'); process.exit(first ? 1 : 0); });
            if (first) setTimeout(() => kernel.kill('SIGKILL'), 2500);`.replace(/"\{connection_file\}"/g, '"FILE"');
        mkdirSync(join(kernels, 'kernels', 'test-taken'));
        writeFileSync(join(kernels, 'kernels', 'test-taken', 'kernel.json'), JSON.stringify({
            argv: [process.execPath, '-e', script, '{connection_file}'], env, display_name: 'Taken', language: 'R', interrupt_mode: 'message'
        }));
        const { sessionId } = await server.json('/sessions', 'POST', { kernelName: 'test-taken' });
        const a = await attach(sessionId);
        a.send(execute('1', 'cat(6 * 7)'));
        await a.finished('1');
        assert.strictEqual(a.output('1'), '42');
        assert.strictEqual(readFileSync(began, 'utf8'), 'xx');
        assert.ok(!a.frames.some((frame) => frame.msg_type === 'kernel_info_reply'), 'what Themisto asked is not for clients');
        await server.fetch(`/sessions/${sessionId}`, { method: 'DELETE' });
    });

    await t.test('a client that does not answer a Close is not waited for', async () => {
        const open = await Themisto.start(['--port', '0', '--jupyter', '--root-dir', temporaryFolder()]); // whose WebSockets are on the HTTP port
        t.after(() => open.stop());
        const { sessionId } = await open.createR();
        const connection = await new Promise<Connection>((resolve, reject) => {
            get(`${open.http}/sessions/${sessionId}/messages?token=${TOKEN}`, {
                headers: { connection: 'Upgrade', upgrade: 'websocket', 'sec-websocket-version': '13', 'sec-websocket-key': 'dGhlIHNhbXBsZSBub25jZQ==' }
            })
                .on('upgrade', (_response, socket) => resolve(socket as Connection))
                .on('response', (response) => reject(new Error(`answered ${response.statusCode}`)))
                .on('error', reject);
        });
        const ended = new Promise<'ended'>((resolve) => connection.once('close', () => resolve('ended')));
        connection.on('error', () => undefined).resume();
        await open.fetch(`/sessions/${sessionId}`, { method: 'DELETE' });
        assert.strictEqual(await Promise.race([ended, new Promise((resolve) => setTimeout(() => resolve('still open'), 12_000))]), 'ended');
        // and Themisto itself is done with it
        for (let tries = 0; (await open.json('/api/status')).connections > 0; tries++) {
            assert.ok(tries < 30, 'still counted');
            await new Promise((resolve) => setTimeout(resolve, 100));
        }
    });

    await t.test('a kernel is found by the name of its kernel.json', async () => {
        const { kernelspecs } = await server.json('/kernelspecs');
        const names = kernelspecs.map((spec: any) => spec.name);
        assert.ok(names.includes('test-r') && names.includes('jovian-r'), names.join());
        const { sessionId } = await server.json('/sessions', 'POST', { kernelName: 'test-r' });
        const a = await attach(sessionId);
        a.send(execute('1', 'cat(6 * 7)'));
        await a.finished('1');
        assert.strictEqual(a.output('1'), '42');
        await a.close();
        const unknown = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelName: 'nope' }) });
        assert.ok(unknown.status >= 400);
        assert.match(await unknown.text(), /nope/);
    });
});

test('SessionManager: a kernel by name, and a restart by someone else', { skip: !canRun && 'themisto, elara or R is missing' }, async (t) => {
    process.env.JUPYTER_PATH = jupyterPath();
    const manager = new SessionManager();
    t.after(() => manager.stopAll());
    const session = await manager.createSession({ kernelName: 'test-r' });
    assert.strictEqual((await session.execute('cat(1 + 1)')).success, true);

    const info = (session as any).info as { httpBase: string; token: string; sessionId: string };
    const restarted = new Promise((resolve) => session.once('restarted', resolve));
    const running = session.execute('Sys.sleep(30)', { timeout: 0 });
    const rejected = assert.rejects(running, /restarted by another client/);
    await new Promise((resolve) => setTimeout(resolve, 300));
    const response = await fetch(`${info.httpBase}/sessions/${info.sessionId}/restart`, { method: 'POST', body: '{}', headers: { authorization: `Bearer ${info.token}` } });
    assert.strictEqual(response.status, 200);
    await Promise.all([restarted, rejected]);
    assert.strictEqual((await session.execute('1')).success, true);
});

test('Themisto starts without Elara, and runs an installed kernel', { skip: !canRun && 'themisto, elara or R is missing' }, async (t) => {
    const server = await Themisto.start([], { JUPYTER_PATH: jupyterPath() }, themistoAlone());
    t.after(() => server.stop());
    for (let i = 0; i < 50 && !server.log.includes('NOTE: no R kernel'); i++) await new Promise((resolve) => setTimeout(resolve, 100)); // (stderr comes by itself)
    assert.match(server.log, /NOTE: no R kernel executable/);
    const r = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r', rHome: R_HOME }) });
    assert.ok(r.status >= 400);
    const { sessionId } = await server.json('/sessions', 'POST', { kernelName: 'test-r' });
    assert.ok(sessionId);
});
