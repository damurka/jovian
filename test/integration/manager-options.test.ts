// What the library gives access to of the supervisor's own: jobs, limits, warm kernels, histories on disk, apps.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { SessionManager } from '../../dist/lib/index.js';
import { canRun, R_HOME, temporaryFolder } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const rHome = R_HOME;

test('jobs, limits and histories through the library', { skip, timeout: 60_000 }, async () => {
    const folder = temporaryFolder();
    const manager = new SessionManager({ limits: { runningSeconds: 3 }, warmKernels: 1, history: { folder, days: 2 } });
    let sessionId = '';
    try {
        const session = await manager.createSession({ rHome, limits: { runningSeconds: 100, memoryMb: 4000 } });
        session.on('error', () => undefined);
        sessionId = session.info.sessionId;
        assert.deepStrictEqual(session.options.limits, { runningSeconds: 3, memoryMb: 4000 }, 'the lesser of the two');

        const job = await session.submit('cat("in a job"); x <- 6 * 7; x', { id: 'mine' });
        assert.strictEqual(job.id, 'mine');
        const done = await job.wait();
        assert.deepStrictEqual([done.status, done.code], ['ok', 'cat("in a job"); x <- 6 * 7; x']);
        assert.match(JSON.stringify(done.output), /in a job.*42/);
        assert.strictEqual((await session.execute('cat(x)')).success, true);

        const slow = await session.submit('Sys.sleep(60)');
        assert.strictEqual((await slow.wait({ timeout: 300 })).status, 'running');
        assert.strictEqual(await session.job(slow.id).cancel(), true);
        assert.strictEqual((await slow.wait()).status, 'cancelled');
        assert.deepStrictEqual((await session.jobs()).map(({ id, status }) => [id, status]), [['mine', 'ok'], [slow.id, 'cancelled']]);
        assert.strictEqual(await job.cancel(), false);
        await assert.rejects(job.status(), /job not found/);
        await assert.rejects(session.submit('1', { id: slow.id }), Error);

        await assert.rejects(session.execute('Sys.sleep(60)', { timeout: 0 }), /3000 ?ms|timed out/, 'no cell runs longer than the limit');

        await session.stop();
        await assert.rejects(session.submit('1'), /ended|stopped|not found/);
        const [saved] = await manager.savedHistories();
        assert.deepStrictEqual([saved.sessionId, saved.running], [sessionId, false]);
        const history = await manager.savedHistory(sessionId);
        assert.deepStrictEqual(history.map((entry) => entry.code).slice(0, 2), ['cat("in a job"); x <- 6 * 7; x', 'cat(x)']);
        assert.ok(history[0].messages.some((message) => message.msgType === 'stream'));
        await assert.rejects(manager.savedHistory('none'), /no history/);
        assert.strictEqual((await manager.request('GET', '/')).api, 2);
    } finally {
        await manager.stopAll();
    }
    // another supervisor finds it
    const later = new SessionManager({ history: { folder } });
    try {
        assert.ok((await later.savedHistories()).some((one) => one.sessionId === sessionId));
    } finally {
        await later.stopAll();
    }
});

test('apps through the library; its own sessions are as ever', { skip, timeout: 60_000 }, async () => {
    const folder = temporaryFolder();
    mkdirSync(join(folder, 'one'));
    writeFileSync(join(folder, 'one', 'app.R'), '1');
    const manager = new SessionManager({ apps: folder });
    try {
        assert.deepStrictEqual((await manager.request('GET', '/hosting/apps')).apps.map((app: any) => app.name), ['one']);
        const session = await manager.createSession({ rHome });
        assert.strictEqual((await session.execute('1 + 1')).success, true);
    } finally {
        await manager.stopAll();
    }
});
