import { test } from 'node:test';
import * as assert from 'node:assert';
import { join, dirname } from 'node:path';
import * as release from '../../../scripts/release.mjs';
import {
    PACKAGE_NAME,
    SUPPORTED_PLATFORMS,
    locateNativeDirectory,
    platformPackageName,
    type NativeLookup
} from '../../../dist/lib/session/native-paths.js';

function lookup(overrides: Partial<NativeLookup> & { present?: string[]; installed?: Record<string, string> } = {}): NativeLookup {
    const present = new Set(overrides.present ?? []);
    const installed = overrides.installed ?? {};
    return {
        env: {},
        platform: 'linux',
        arch: 'x64',
        sourceBuildDir: join('repo', 'dist', 'native', 'Release'),
        exists: (path) => present.has(path),
        resolvePackageJson: (name) => installed[name],
        ...overrides
    };
}

test('platformPackageName', async (t) => {
    await t.test('maps every supported platform to jovian-<os>-<cpu>', () => {
        for (const key of SUPPORTED_PLATFORMS) {
            const [os, cpu] = key.split('-');
            assert.strictEqual(platformPackageName(os, cpu), `@damurka/jovian-${key}`);
        }
    });

    await t.test('is undefined for anything else', () => {
        assert.strictEqual(platformPackageName('win32', 'arm64'), undefined);
        assert.strictEqual(platformPackageName('linux', 'arm'), undefined);
        assert.strictEqual(platformPackageName('linux', 'riscv64'), undefined);
        assert.strictEqual(platformPackageName('freebsd', 'x64'), undefined);
    });
});

test('locateNativeDirectory', async (t) => {
    await t.test('JOVIAN_NATIVE_DIR wins over an installed platform package', () => {
        const pkg = join('nm', '@damurka/jovian-linux-x64', 'package.json');
        const found = locateNativeDirectory(lookup({
            env: { JOVIAN_NATIVE_DIR: 'custom' },
            installed: { '@damurka/jovian-linux-x64': pkg },
            present: [join('custom', 'themisto'), join(dirname(pkg), 'bin', 'themisto')]
        }));
        assert.deepStrictEqual(found, { dir: 'custom', source: 'JOVIAN_NATIVE_DIR' });
    });

    await t.test('an override without a supervisor in it is an error, not a silent fallback', () => {
        assert.throws(
            () => locateNativeDirectory(lookup({ env: { JOVIAN_NATIVE_DIR: 'custom' } })),
            /JOVIAN_NATIVE_DIR is set to 'custom'/
        );
    });

    await t.test('uses the installed platform package when there is no override', () => {
        const pkg = join('nm', '@damurka/jovian-linux-x64', 'package.json');
        const bin = join(dirname(pkg), 'bin');
        const found = locateNativeDirectory(lookup({
            installed: { '@damurka/jovian-linux-x64': pkg },
            present: [join(bin, 'themisto')]
        }));
        assert.deepStrictEqual(found, { dir: bin, source: 'platform package' });
    });

    await t.test('looks for themisto.exe on Windows', () => {
        const pkg = join('nm', '@damurka/jovian-win32-x64', 'package.json');
        const bin = join(dirname(pkg), 'bin');
        const found = locateNativeDirectory(lookup({
            platform: 'win32',
            installed: { '@damurka/jovian-win32-x64': pkg },
            present: [join(bin, 'themisto.exe')]
        }));
        assert.strictEqual(found.dir, bin);
    });

    for (const [archive, unpacked] of [['app.asar', 'app.asar.unpacked'], ['node_modules.asar', 'node_modules.asar.unpacked']]) {
        await t.test(`in a packaged Electron app: beside ${archive}, not in it`, () => {
            const inside = join('resources', archive, 'node_modules', '@damurka', 'jovian-linux-x64');
            const outside = join('resources', unpacked, 'node_modules', '@damurka', 'jovian-linux-x64', 'bin');
            const installed = { '@damurka/jovian-linux-x64': join(inside, 'package.json') };
            // (Electron shows what is unpacked inside the archive as well)
            const found = locateNativeDirectory(lookup({ installed, present: [join(inside, 'bin', 'themisto'), join(outside, 'themisto')] }));
            assert.deepStrictEqual(found, { dir: outside, source: 'platform package' });
            assert.throws(() => locateNativeDirectory(lookup({ installed, present: [join(inside, 'bin', 'themisto')] })), /inside an asar archive.*asarUnpack/);
        });
    }

    await t.test('a folder that is only named like an archive is left alone', () => {
        const pkg = join('my.asar.d', 'node_modules', '@damurka', 'jovian-linux-x64', 'package.json');
        const dir = join(dirname(pkg), 'bin');
        const found = locateNativeDirectory(lookup({ installed: { '@damurka/jovian-linux-x64': pkg }, present: [join(dir, 'themisto')] }));
        assert.strictEqual(found.dir, dir);
    });

    await t.test('falls back to a source build', () => {
        const dir = join('repo', 'dist', 'native', 'Release');
        const found = locateNativeDirectory(lookup({ present: [join(dir, 'themisto')] }));
        assert.deepStrictEqual(found, { dir, source: 'source build' });
    });

    await t.test('names the missing package on a supported platform', () => {
        assert.throws(() => locateNativeDirectory(lookup()), /@damurka\/jovian-linux-x64/);
    });

    await t.test('lists the supported platforms on an unsupported one', () => {
        assert.throws(
            () => locateNativeDirectory(lookup({ platform: 'freebsd' })),
            /no prebuilt kernels for freebsd-x64.*win32-x64/
        );
    });
});
test('the published package.json', async (t) => {
    const manifest = release.mainManifest('1.2.3');

    await t.test('can be require()d from CommonJS: every entry has a default condition', () => {
        for (const [entry, conditions] of Object.entries(manifest.exports)) {
            if (typeof conditions === 'string') continue;
            assert.ok(conditions.default, `${entry} has no default condition`);
            assert.strictEqual(conditions.default, conditions.import);
        }
    });

    await t.test('requires a Node that can require() an ES module without a warning (22.13)', () => {
        assert.strictEqual(manifest.engines.node, '>=22.13.0');
    });
});

test('the runtime and the release script agree', async (t) => {
    await t.test('on the main package name', () => {
        assert.strictEqual(release.PACKAGE, PACKAGE_NAME);
    });

    await t.test('on the platforms, and on each platform package name', () => {
        assert.deepStrictEqual(Object.keys(release.TARGETS), [...SUPPORTED_PLATFORMS]);
        const manifest = release.mainManifest('1.2.3');
        for (const key of SUPPORTED_PLATFORMS) {
            const [os, cpu] = key.split('-');
            const name = platformPackageName(os, cpu);
            assert.strictEqual(release.platformManifest('1.2.3', key).name, name);
            assert.strictEqual(manifest.optionalDependencies[name!], '1.2.3');
        }
    });
});
