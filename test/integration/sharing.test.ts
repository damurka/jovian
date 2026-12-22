// Several clients on one kernel, what a client missed, and kernels found by name.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { SessionManager } from '../../dist/lib/index.js';
import { canRun, jupyterPath, R_HOME, Socket, Themisto, themistoAlone, TOKEN } from './themisto.ts';

const execute = (id: string, code: string) => ({ type: 'execute', id, code, options: {} });
const reply = (id: string) => (frame: any) => frame.msg_type === 'execute_reply' && frame.parent_msg_id === id;

test('sharing kernels', { skip: !canRun && 'themisto, elara or R is missing' }, async (t) => {
    const server = await Themisto.start([], { JUPYTER_PATH: jupyterPath() });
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
        for (const socket of late) await socket.waitFor((frame) => frame.type === 'kernelRestarted');
        await Promise.all(late.map((socket) => socket.close()));
        await a.waitFor((frame) => frame.type === 'kernelRestarted', 'kernelRestarted');
        a.send(execute('2', 'cat(exists("x"))'));
        await a.finished('2');
        assert.strictEqual(a.output('2'), 'FALSE');
        await server.fetch(`/sessions/${sessionId}`, { method: 'DELETE' });
        assert.match((await a.waitFor((frame) => frame.type === 'kernelExit')).reason, /stopped/);
        assert.strictEqual((await a.closed).code, 1000);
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
    assert.match(server.log, /NOTE: no R kernel executable/);
    const r = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r', rHome: R_HOME }) });
    assert.ok(r.status >= 400);
    const { sessionId } = await server.json('/sessions', 'POST', { kernelName: 'test-r' });
    assert.ok(sessionId);
});
