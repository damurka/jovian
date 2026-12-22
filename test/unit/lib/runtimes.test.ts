import { test } from 'node:test';
import * as assert from 'node:assert';
import { withAbsolutePaths, withDiscoveredRuntime } from '../../../dist/lib/session/runtimes.js';

// The search itself is Themisto's, and so are its tests (native/test/themisto/runtimes_test.cpp).

test('withDiscoveredRuntime', async (t) => {
    const discover = (found: Record<string, string>) => {
        const asked: string[] = [];
        return { asked, find: async (field: string) => { asked.push(field); return found[field]; } };
    };
    const everything = { rHome: '/usr/lib/R', pythonHome: '/usr', stataHome: '/opt/stata19', arkPath: '/usr/bin/ark' };

    await t.test('fills in what the kernel type needs, and asks for nothing else', async () => {
        const cases = [
            [{ workingDirectory: '/p' }, { rHome: '/usr/lib/R' }], // R is the default
            [{ kernelType: 'python' }, { pythonHome: '/usr' }],
            [{ kernelType: 'stata' }, { stataHome: '/opt/stata19' }],
            [{ kernelType: 'ark' }, { rHome: '/usr/lib/R', arkPath: '/usr/bin/ark' }],
            [{ kernelType: 'jupyter' }, {}],
            [{ kernelName: 'python3' }, {}]
        ] as const;
        for (const [given, added] of cases) {
            const { asked, find } = discover(everything);
            assert.deepStrictEqual(await withDiscoveredRuntime(given, find), { ...given, ...added });
            assert.deepStrictEqual(asked, Object.keys(added));
        }
    });

    await t.test('never overrides what the caller passed', async () => {
        const { asked, find } = discover(everything);
        const given = { kernelType: 'r' as const, rHome: '/my/R' };
        assert.strictEqual(await withDiscoveredRuntime(given, find), given);
        assert.deepStrictEqual(asked, []);
    });

    await t.test('leaves the options as they are when nothing is found', async () => {
        const given = { kernelType: 'python' as const };
        assert.strictEqual(await withDiscoveredRuntime(given, discover({}).find), given);
    });
});

test('withAbsolutePaths', async (t) => {
    await t.test('resolves every path option against the given directory', () => {
        const resolved = withAbsolutePaths(
            { rHome: 'R', pythonHome: '../py', stataHome: '/opt/stata19', workingDirectory: 'work', pandocPath: 'tools/pandoc', kernelType: 'r' },
            '/home/me/project',
            'linux'
        );
        assert.deepStrictEqual(resolved, {
            rHome: '/home/me/project/R',
            pythonHome: '/home/me/py',
            stataHome: '/opt/stata19',
            workingDirectory: '/home/me/project/work',
            pandocPath: '/home/me/project/tools/pandoc',
            kernelType: 'r'
        });
    });

    await t.test('resolves each entry of a path list', () => {
        assert.strictEqual(withAbsolutePaths({ rLibs: 'lib;D:\\shared' }, 'C:\\proj', 'win32').rLibs, 'C:\\proj\\lib;D:\\shared');
        assert.strictEqual(withAbsolutePaths({ pythonPath: 'src:/usr/share/py' }, '/proj', 'linux').pythonPath, '/proj/src:/usr/share/py');
    });

    await t.test('passes an absolute path on exactly as written', () => {
        assert.strictEqual(withAbsolutePaths({ rHome: 'C:/Program Files/R/R-4.6.0' }, 'D:\\work', 'win32').rHome, 'C:/Program Files/R/R-4.6.0');
        assert.strictEqual(withAbsolutePaths({ rHome: '/opt/R-4.6' }, 'D:\\work', 'win32').rHome, '/opt/R-4.6');
    });

    await t.test('leaves unset and empty options alone', () => {
        assert.deepStrictEqual(withAbsolutePaths({ kernelType: 'python', rHome: '' }, '/proj', 'linux'), { kernelType: 'python', rHome: '' });
    });
});
