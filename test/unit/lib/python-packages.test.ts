// The installs themselves are Themisto's: native/test/themisto/packages_test.cpp, test/integration/packages.test.ts.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { isAbsolute, join, resolve } from 'node:path';
import { pythonInstallRequest, venvPython, venvSitePackages } from '../../../dist/lib/session/python-packages.js';
import { followInstall } from '../../../dist/lib/session/supervisor-http.js';

test('venvPython and venvSitePackages', () => {
    assert.strictEqual(venvPython('C:\\env', 'win32'), join('C:\\env', 'Scripts', 'python.exe'));
    assert.strictEqual(venvPython('/env', 'linux'), join('/env', 'bin', 'python'));
    assert.strictEqual(venvSitePackages('C:\\env', '3.12.10', 'win32'), join('C:\\env', 'Lib', 'site-packages'));
    assert.strictEqual(venvSitePackages('/env', '3.12.10', 'linux'), join('/env', 'lib', 'python3.12', 'site-packages'));
});

test('pythonInstallRequest() makes the app\'s folder absolute: the supervisor has a working directory of its own', () => {
    const request = pythonInstallRequest({ name: 'six', appDir: 'app' }, { whenInUse: 'defer' }) as Record<string, unknown>;
    assert.ok(isAbsolute(request.appDir as string));
    assert.strictEqual(request.appDir, resolve('app'));
    assert.deepStrictEqual([request.name, request.whenInUse, request.timeoutMs], ['six', 'defer', undefined]);
});

test('followInstall', async (t) => {
    // the bytes of these lines, in pieces that split lines and characters
    async function* streamOf(...events: object[]) {
        const bytes = Buffer.from(events.map((event) => `${JSON.stringify(event)}\n\n`).join(''));
        for (let at = 0; at < bytes.length; at += 7) yield bytes.subarray(at, at + 7);
    }

    await t.test('tells of output and progress, and gives the result', async () => {
        const lines: string[] = [];
        const progress: object[] = [];
        const result = await followInstall(streamOf(
            { type: 'output', line: 'Prüfe “six”' },
            { type: 'progress', phase: 'installing', done: 1, total: 2 },
            { type: 'result', version: '1.0', changed: true }
        ), { onOutput: (line) => lines.push(line), onProgress: (p: object) => progress.push(p) });
        assert.deepStrictEqual(result, { version: '1.0', changed: true });
        assert.deepStrictEqual(lines, ['Prüfe “six”']);
        assert.deepStrictEqual(progress, [{ phase: 'installing', done: 1, total: 2 }]);
    });

    await t.test('rejects with the error it ends with, or for want of an end', async () => {
        await assert.rejects(followInstall(streamOf({ type: 'error', name: 'PackagesInUse', message: 'in use', sessions: ['a'] }), {}),
            (e: Error & { sessions?: string[] }) => e.name === 'PackagesInUse' && e.message === 'in use' && e.sessions?.[0] === 'a');
        await assert.rejects(followInstall(streamOf({ type: 'output', line: 'x' }), {}), /ended without a result/);
    });
});
