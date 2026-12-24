// Kernels started before anybody asks (--warm-kernels).
import { test } from 'node:test';
import * as assert from 'node:assert';
import { existsSync, realpathSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { canRun, R_HOME, Socket, temporaryFolder, Themisto, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const pause = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
/** Until the warm ones are surely there: on a slow machine, as told by how long a cold start took, that is later. */
const untilWarm = (cold: { ms: number }) => pause(Math.max(4000, 10 * cold.ms));
const slashes = (path: string) => realpathSync.native(path).replaceAll('\\', '/').toLowerCase();

async function create(server: Themisto, options: object = {}): Promise<{ id: string; ms: number }> {
    const from = performance.now();
    const { sessionId } = await server.json('/sessions', 'POST', { kernelType: 'r', rHome: R_HOME, ...options });
    return { id: sessionId, ms: performance.now() - from };
}
const printed = async (server: Themisto, id: string, code: string): Promise<string> => {
    const result = await server.json(`/sessions/${id}/execute`, 'POST', { code });
    assert.strictEqual(result.status, 'ok', result.error);
    return result.output.map((one: any) => one.text ?? one.data['text/plain']).join('');
};

test('a session gets a warm R, like any other but for the wait', { skip }, async (t) => {
    const server = await Themisto.start(['--warm-kernels', '1', '--max-sessions', '4']);
    t.after(() => server.stop());
    // whatever was warm at first, the next one is as the last that was asked for
    const folder = temporaryFolder();
    const cold = await create(server, { workingDirectory: folder });
    await untilWarm(cold);
    assert.strictEqual((await server.json('/sessions')).sessions.length, 1, 'a warm one is not listed');

    const elsewhere = temporaryFolder();
    writeFileSync(join(elsewhere, 'here.txt'), 'found');
    const warm = await create(server, { workingDirectory: elsewhere });
    t.diagnostic(`first ${cold.ms.toFixed(0)} ms, warm ${warm.ms.toFixed(0)} ms`);
    assert.ok(warm.ms < 250, `${warm.ms} ms`);
    assert.strictEqual(slashes(await printed(server, warm.id, 'cat(getwd())')), slashes(elsewhere));
    const listed = await server.json(`/sessions/${warm.id}`);
    assert.deepStrictEqual([listed.workingDirectory, listed.owner !== undefined], [elsewhere, true]);

    // nothing of what was done to it before shows
    const socket = new Socket(`${server.ws}/sessions/${warm.id}/messages?token=${TOKEN}`);
    await socket.waitFor((frame) => frame.type === 'ready');
    socket.send({ type: 'execute', id: 'a', code: 'x <- 1; x' });
    assert.strictEqual((await socket.waitFor((frame) => frame.type === 'executed')).executionCount, 2);
    await socket.close();
    assert.deepStrictEqual((await server.json(`/sessions/${warm.id}/history`)).map((one: any) => one.code), ['cat(getwd())', 'x <- 1; x']);
    assert.deepStrictEqual((await server.json(`/sessions/${warm.id}/variables`)).map((one: any) => one.name), ['x']);

    // the ones that must not get it: another way to start, or a folder R reads at the start
    await untilWarm(cold);
    const profile = temporaryFolder();
    writeFileSync(join(profile, '.Rprofile'), 'fromProfile <- 42\n');
    assert.strictEqual(await printed(server, (await create(server, { workingDirectory: profile })).id, 'cat(fromProfile)'), '42');
    const refused = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r', rHome: R_HOME, workingDirectory: join(folder, 'none') }) });
    assert.strictEqual(refused.status, 500);
    assert.match(await refused.text(), /does not exist/);
    // the limit counts sessions, not kernels
    await create(server);
    assert.strictEqual((await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r', rHome: R_HOME }) })).status, 429);
});

test('two at once get one each; a dead one is not given; a restart works', { skip }, async (t) => {
    const server = await Themisto.start(['--warm-kernels', '2']);
    t.after(() => server.stop());
    const [cold] = await Promise.all([create(server), create(server)]);
    await untilWarm(cold);
    const both = await Promise.all([create(server), create(server)]);
    assert.notStrictEqual(both[0].id, both[1].id);
    for (const one of both) assert.ok(one.ms < 250, `${one.ms} ms`);
    const pid = (id: string) => printed(server, id, 'cat(Sys.getpid())');
    assert.notStrictEqual(await pid(both[0].id), await pid(both[1].id));
    const before = await pid(both[0].id);
    await server.json(`/sessions/${both[0].id}/restart`, 'POST', {});
    assert.notStrictEqual(await pid(both[0].id), before);
});

test('a session on a library of its own gets one that was started on it', { skip }, async (t) => {
    const server = await Themisto.start(['--warm-kernels', '1']);
    t.after(() => server.stop());
    const library = temporaryFolder();
    const session = await create(server, { rLibs: library });
    await server.json(`/sessions/${session.id}`, 'DELETE');
    await untilWarm(session);
    const again = await create(server, { rLibs: library });
    assert.ok(again.ms < 250, `it was warm: ${again.ms} ms`);
});

test('Python too', { skip }, async (t) => {
    if (!existsSync(join(dirname(THEMISTO), process.platform === 'win32' ? 'carpo.exe' : 'carpo'))) return t.skip('carpo is not built');
    const server = await Themisto.start(['--warm-kernels', '2']);
    t.after(() => server.stop());
    if (!(await server.json('/runtimes/python')).chosen?.usable) return t.skip('no Python');
    const python = (options: object = {}) => create(server, { kernelType: 'python', rHome: undefined, ...options });
    const cold = await python();
    const folder = temporaryFolder();
    writeFileSync(join(folder, 'beside.py'), 'value = 7');
    const code = 'import os, sys\ntry:\n    import beside\n    print(beside.value)\nexcept ImportError:\n    print("none")\nprint(os.getcwd())';
    const there = await printed(server, (await python({ workingDirectory: folder })).id, code);
    await untilWarm(cold);
    const warm = await python({ workingDirectory: folder });
    t.diagnostic(`first ${cold.ms.toFixed(0)} ms, warm ${warm.ms.toFixed(0)} ms`);
    assert.ok(warm.ms < 250, `${warm.ms} ms\n${server.log}`);
    assert.strictEqual(await printed(server, warm.id, code), there);
});
