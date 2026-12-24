import { test } from 'node:test';
import * as assert from 'node:assert';
import { withAbsolutePaths } from '../../../dist/lib/session/runtimes.js';

// The search itself is Themisto's, and so are its tests (native/test/themisto/runtimes_test.cpp).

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
