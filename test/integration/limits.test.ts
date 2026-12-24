// What a session may use: memory, time and how many sessions there are.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { spawnSync } from 'node:child_process';
import { canRun, jupyterPath, R_HOME, Socket, temporaryFolder, Themisto, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const run = (server: Themisto, id: string, code: string, options: object = {}) => server.json(`/sessions/${id}/execute`, 'POST', { code, ...options });

test('a limit that is no number is refused at the start', { skip }, () => {
    for (const args of [['--max-sessions', '0'], ['--max-memory-mb', 'much'], ['--max-running-seconds', '-1']]) {
        const result = spawnSync(THEMISTO, args, { env: { ...process.env, JOVIAN_SUPERVISOR_TOKEN: TOKEN }, encoding: 'utf8', timeout: 20_000 });
        assert.strictEqual(result.status, 1, args.join(' '));
        assert.match(result.stderr, /takes a number from 1 /);
    }
});

test('memory: more than the limit cannot be allocated, and the session goes on', { skip: skip || (process.platform === 'darwin' && 'not on macOS') }, async (t) => {
    // What R takes before it does anything counts too, and differs widely: OpenBLAS maps memory for each processor
    let itself = 140;
    if (process.platform === 'linux') {
        const free = await Themisto.start();
        t.after(() => free.stop());
        const { sessionId: id } = await free.createR();
        const said = await run(free, id, 'cat(grep("^VmData", readLines("/proc/self/status"), value = TRUE))');
        itself = Math.ceil(Number(/VmData:\s*(\d+) kB/.exec(JSON.stringify(said.output).replaceAll('\\t', ' '))![1]) / 1024);
        t.diagnostic(`R itself: ${itself} MB`);
    }
    const most = itself + 460;
    const server = await Themisto.start(['--max-memory-mb', String(most)]);
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const fits = await run(server, sessionId, 'x <- numeric(2e7); y <- 1'); // 160 MB
    assert.strictEqual(fits.status, 'ok', JSON.stringify(fits));
    for (const code of ['z <- numeric(1.2e8)', 'z <- lapply(1:20, function(i) numeric(1e7) + i)']) {
        const result = await run(server, sessionId, code);
        assert.strictEqual(result.status, 'error', code);
        assert.match(result.error, /cannot allocate|exhausted/);
    }
    assert.strictEqual((await run(server, sessionId, 'stopifnot(y == 1, length(x) == 2e7)')).status, 'ok');
    // a session may ask for less, not for more; and a restart keeps it
    const limited = async (memoryMb: number) => {
        const { sessionId: id } = await server.json('/sessions', 'POST', { kernelType: 'r', rHome: R_HOME, limits: { memoryMb } });
        return (await server.json(`/sessions/${id}`)).options.limits;
    };
    assert.deepStrictEqual([await limited(most - 200), await limited(most + 9000)], [{ memoryMb: most - 200 }, { memoryMb: most }]);
    await server.json(`/sessions/${sessionId}/restart`, 'POST', {});
    assert.strictEqual((await run(server, sessionId, 'z <- numeric(1.2e8)')).status, 'error');
});

test('time: whoever sent the code, and whatever timeout they asked for', { skip }, async (t) => {
    const server = await Themisto.start(['--jupyter', '--root-dir', temporaryFolder(), '--max-running-seconds', '1']);
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    for (const options of [{}, { timeout: 60_000 }, { timeout: 60_000, interruptOnTimeout: false }]) {
        const from = Date.now();
        assert.strictEqual((await run(server, sessionId, 'Sys.sleep(20)', options)).status, 'timeout');
        assert.ok(Date.now() - from < 4000);
    }
    assert.match((await run(server, sessionId, 'Sys.sleep(20)', { timeout: 200 })).error, /200ms/);

    const jupyter = new Socket(`${server.ws}/api/kernels/${sessionId}/channels?token=${TOKEN}`);
    await jupyter.opened;
    const from = Date.now();
    jupyter.request('execute_request', { code: 'Sys.sleep(20)', silent: false, store_history: true, user_expressions: {}, allow_stdin: false, stop_on_error: false }, 'long');
    await jupyter.finished('long');
    assert.ok(Date.now() - from < 5000, `${Date.now() - from} ms`);
    await jupyter.close();
    assert.strictEqual((await run(server, sessionId, 'Sys.sleep(0.5)')).status, 'ok');

    // An interrupt that is not heeded. Sent as Jupyter's, since the queue tells its own clients of the timeout.
    const socket = new Socket(`${server.ws}/sessions/${sessionId}/messages?token=${TOKEN}`);
    await socket.waitFor((frame) => frame.type === 'ready');
    socket.send({ type: 'execute', id: 'deaf', code: 'suspendInterrupts(repeat {})' });
    assert.strictEqual((await socket.waitFor((frame) => frame.type === 'executed' && frame.id === 'deaf')).status, 'timeout');
    const exited = await socket.waitFor((frame) => frame.type === 'kernelExit', 30_000);
    assert.match(JSON.stringify(exited), /the session's limit/);
    await socket.close();
});

test('how many sessions a user may have', { skip }, async (t) => {
    const server = await Themisto.start(['--jupyter', '--root-dir', temporaryFolder(), '--max-sessions', '2'], { JUPYTER_PATH: jupyterPath() });
    t.after(() => server.stop());
    // all at once, and still no more than two
    const all = await Promise.allSettled([1, 2, 3, 4].map(() => server.createR()));
    const made = all.filter((one) => one.status === 'fulfilled').map((one) => (one as PromiseFulfilledResult<{ sessionId: string }>).value.sessionId);
    assert.strictEqual(made.length, 2);
    for (const one of all) if (one.status === 'rejected') assert.match(String(one.reason), /429 .*limit of 2 sessions/);
    const jupyter = () => server.fetch('/api/kernels', { method: 'POST', body: '{"name":"test-r"}' });
    assert.strictEqual((await jupyter()).status, 429);
    await server.json(`/sessions/${made[0]}/restart`, 'POST', {}); // not another one
    await server.json(`/sessions/${made[0]}`, 'DELETE');
    assert.strictEqual((await jupyter()).status, 201);
    assert.strictEqual((await jupyter()).status, 429);
});
