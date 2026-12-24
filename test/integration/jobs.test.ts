// Code run with nothing but HTTP: an answer with what came of it, line by line as it comes, and jobs that nobody waits for.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { canRun, Socket, Themisto, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const printed = (result: any) => result.output.filter((one: any) => one.output_type === 'stream').map((one: any) => one.text).join('');

test('code over HTTP, and jobs', { skip }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const base = `/sessions/${sessionId}`;
    const execute = (code: string, options: object = {}) => server.json(`${base}/execute`, 'POST', { code, ...options });

    await t.test('execute: what it printed, its value and how it ended', async () => {
        const result = await execute('cat("a\\n"); cat("b\\n"); x <- 20; x + 1');
        assert.deepStrictEqual([result.status, result.executionCount], ['ok', 1]);
        assert.match(printed(result), /^a\nb\n/);
        assert.match(JSON.stringify(result.output), /21/);
        const failed = await execute('stop("on purpose")');
        assert.strictEqual(failed.status, 'error');
        assert.match(failed.error, /on purpose/);
        assert.strictEqual(failed.output.at(-1).output_type, 'error');
        assert.strictEqual((await execute('x', { userExpressions: { twice: 'x * 2' } })).userExpressions.twice.data['text/plain'].includes('40'), true);
        // it was answered: nothing is kept
        assert.deepStrictEqual((await server.json(`${base}/jobs`)).jobs, []);
    });

    await t.test('a timeout, a question nobody can answer, and what is no request', async () => {
        const late = await execute('cat("before"); Sys.sleep(30)', { timeout: 300 });
        assert.deepStrictEqual([late.status, printed(late)], ['timeout', 'before']);
        const asked = await execute('readline("name? ")', { allowStdin: true });
        assert.match(printed(asked), /didn't allow interactive input/); // R goes on with ""
        for (const [body, status] of [['{', 400], ['{}', 400], ['{"code":"1","timeout":"soon"}', 400]] as const) {
            assert.strictEqual((await server.fetch(`${base}/execute`, { method: 'POST', body })).status, status, body);
        }
        assert.strictEqual((await server.fetch('/sessions/none/execute', { method: 'POST', body: '{"code":"1"}' })).status, 404);
    });

    await t.test('a stream: the output as it comes, then the end', async () => {
        const response = await server.fetch(`${base}/execute`, { method: 'POST', body: JSON.stringify({ code: 'for (i in 1:3) { cat(i); Sys.sleep(0.3) }', stream: true }) });
        const events: any[] = [];
        const times: number[] = [];
        let rest = '';
        for await (const chunk of response.body!.pipeThrough(new TextDecoderStream() as any) as any) {
            const lines = (rest + chunk).split('\n');
            rest = lines.pop()!;
            for (const line of lines.filter(Boolean)) {
                events.push(JSON.parse(line));
                times.push(Date.now());
            }
        }
        assert.strictEqual(events[0].type, 'started');
        assert.strictEqual(events.filter((event) => event.type === 'output').map((event) => event.output.text).join(''), '123');
        assert.deepStrictEqual([events.at(-1).type, events.at(-1).status], ['result', 'ok']);
        assert.ok(times.at(-1)! - times[1] > 500, 'the first output came before the end');
    });

    await t.test('jobs: submitted, asked about, waited for, cancelled, in one queue with everybody else', async () => {
        const submit = (id: string, code: string) => server.json(`${base}/jobs`, 'POST', { id, code });
        assert.strictEqual((await submit('slow', 'Sys.sleep(1); cat("done"); y <- 5')).id, 'slow');
        await submit('stuck', 'cat("in"); Sys.sleep(60)');
        await submit('never', 'cat("ran")');
        await submit('last', 'cat(y)');
        assert.strictEqual((await server.fetch(`${base}/jobs`, { method: 'POST', body: '{"id":"last","code":"1"}' })).status, 409);
        assert.deepStrictEqual((await server.json(`${base}/jobs`)).jobs.map((job: any) => job.id), ['slow', 'stuck', 'never', 'last']);

        const socket = new Socket(`${server.ws}${base}/messages?token=${TOKEN}`);
        await socket.waitFor((frame) => frame.type === 'ready');
        const slow = await server.json(`${base}/jobs/slow?wait=20000`);
        assert.deepStrictEqual([slow.status, printed(slow)], ['ok', 'done']);
        assert.strictEqual((await server.json(`${base}/jobs/last?wait=200`)).status, 'queued');
        assert.deepStrictEqual(await server.json(`${base}/jobs/never`, 'DELETE'), { id: 'never', cancelled: true });
        while (printed(await server.json(`${base}/jobs/stuck`)) !== 'in') await new Promise((resolve) => setTimeout(resolve, 30));
        await server.json(`${base}/jobs/stuck`, 'DELETE');
        assert.strictEqual((await server.json(`${base}/jobs/stuck?wait=10000`)).status, 'cancelled');
        assert.strictEqual((await server.json(`${base}/jobs/never`)).status, 'cancelled');
        const last = await server.json(`${base}/jobs/last?wait=20000`);
        assert.deepStrictEqual([last.status, printed(last)], ['ok', '5']);
        // others see the output, but are not told of executions that are not theirs
        await socket.waitFor((frame) => frame.msg_type === 'stream' && frame.parent_msg_id === 'last');
        assert.ok(!socket.frames.some((frame) => frame.type === 'executed' || frame.msg_type === 'execute_reply'));
        await socket.close();
        assert.deepStrictEqual(await server.json(`${base}/jobs/last`, 'DELETE'), { id: 'last', cancelled: false });
        assert.strictEqual((await server.fetch(`${base}/jobs/last`)).status, 404);
    });

    await t.test('a job cancelled as it is sent, many times: the next is never hit', async () => {
        // (R on Windows looks for an interrupt twice a second while it sleeps)
        for (let i = 0; i < 8; i++) {
            await server.json(`${base}/jobs`, 'POST', { id: `c${i}`, code: 'Sys.sleep(20)' });
            await server.json(`${base}/jobs/c${i}`, 'DELETE');
            const next = await execute('cat("fine")');
            assert.deepStrictEqual([next.status, printed(next)], ['ok', 'fine'], `round ${i}`);
        }
    });

    await t.test('a client that leaves leaves its execution running', async () => {
        const abort = new AbortController();
        const request = server.fetch(`${base}/execute`, { method: 'POST', body: '{"id":"left","code":"Sys.sleep(1); cat(7)"}', signal: abort.signal });
        setTimeout(() => abort.abort(), 300);
        await assert.rejects(request);
        const left = await server.json(`${base}/jobs/left?wait=10000`);
        assert.deepStrictEqual([left.status, printed(left)], ['ok', '7']);
    });

    await t.test('a job whose kernel is restarted, or its session stopped', async () => {
        await server.json(`${base}/jobs`, 'POST', { id: 'r1', code: 'Sys.sleep(60)' });
        await server.json(`${base}/jobs`, 'POST', { id: 'r2', code: '1' });
        await server.json(`${base}/restart`, 'POST', {});
        for (const id of ['r1', 'r2']) assert.match((await server.json(`${base}/jobs/${id}`)).error, /restarted/);
        assert.strictEqual((await execute('1')).status, 'ok');
        const waiting = execute('Sys.sleep(60)');
        await new Promise((resolve) => setTimeout(resolve, 200));
        await server.json(base, 'DELETE');
        assert.strictEqual((await waiting).status, 'failed');
    });
});
