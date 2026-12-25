#!/usr/bin/env node
// Installs the packed tarballs into a scratch project the way a user would
// (main package + this machine's platform package, from tarballs, not from
// the source tree) and starts a real kernel from them.
//
//   node scripts/release-smoke.mjs --dir dist/release/tarballs [--python]
//
// rHome / pythonHome are deliberately not passed: the library has to find R and
// Python itself, as it does for a user.
// R_LIBS is pointed at an empty scratch library, which has to stay empty: the R
// kernel carries its own R code (hera) and installs nothing, and a hera in your
// own R library is not what it runs.

import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { currentTarget, PACKAGE } from './release.mjs';

const args = process.argv.slice(2);
const option = (name) => (args.includes(`--${name}`) ? args[args.indexOf(`--${name}`) + 1] : undefined);
const dir = resolve(option('dir') ?? 'dist/release/tarballs');
const withPython = args.includes('--python');

const tarballPrefix = PACKAGE.replace('@', '').replace('/', '-');
const target = currentTarget();
const files = readdirSync(dir);
const platformTarball = files.find((f) => f.startsWith(`${tarballPrefix}-${target}-`) && f.endsWith('.tgz'));
const mainTarball = files.find((f) => f.startsWith(`${tarballPrefix}-`) && f.endsWith('.tgz') && !/-(win32|linux|darwin)-/.test(f));
if (!platformTarball || !mainTarball) {
    console.error(`smoke: need both ${tarballPrefix}-<version>.tgz and ${tarballPrefix}-${target}-<version>.tgz in ${dir} (found: ${files.join(', ') || 'nothing'})`);
    process.exit(1);
}

const project = mkdtempSync(join(tmpdir(), 'jovian-smoke-'));
const rlib = join(project, 'rlib');
mkdirSync(rlib);
console.log(`smoke: scratch project ${project}`);

function run(command, commandArgs, options = {}) {
    const result = spawnSync(command, commandArgs, { cwd: project, stdio: 'inherit', shell: true, ...options });
    if (result.status !== 0) {
        console.error(`smoke: '${command} ${commandArgs.join(' ')}' failed (${result.status ?? result.signal})`);
        process.exit(1);
    }
}

writeFileSync(join(project, 'package.json'), JSON.stringify({ name: 'smoke', private: true, type: 'module' }));
// The optional platform dependencies of the main package do not exist on the
// registry yet; the platform tarball for this machine is installed directly.
run('npm', ['install', '--omit=optional', '--no-audit', '--no-fund', '--loglevel=error',
    `"${join(dir, platformTarball)}"`, `"${join(dir, mainTarball)}"`]);

writeFileSync(join(project, 'smoke.mjs'), `
import { SessionManager } from '${PACKAGE}';

const manager = new SessionManager();
let failed = false;
const check = (label, ok, detail) => {
    console.log((ok ? 'ok   ' : 'FAIL ') + label + (ok ? '' : ': ' + detail));
    failed ||= !ok;
};

try {
    const r = await manager.createSession({ kernelType: 'r' });
    r.on('error', () => {});
    const sum = await r.execute('1 + 1');
    check('R: 1 + 1', sum.success && JSON.stringify(sum.output).includes('[1] 2'), JSON.stringify(sum));
    // hera is built into the kernel and loaded as tools:jovian (no package to find in the library)
    const hera = await r.execute('as.environment("tools:jovian")$.elara.version');
    check('R: hera loaded (tools:jovian)', hera.success && /\\d+\\.\\d+\\.\\d+/.test(JSON.stringify(hera.output)), JSON.stringify(hera));
    const completion = await r.complete('me', 2);
    check('R: complete()', Array.isArray(completion?.matches) && completion.matches.length > 0, JSON.stringify(completion));

    if (${withPython}) {
        const py = await manager.createSession({ kernelType: 'python' });
        py.on('error', () => {});
        const total = await py.execute('sum(range(1, 11))');
        check('Python: sum(range(1, 11))', total.success && JSON.stringify(total.output).includes('"55"'), JSON.stringify(total));
    }
} catch (error) {
    check('session', false, String(error?.stack ?? error));
} finally {
    await manager.stopAll();
}
process.exit(failed ? 1 : 0);
`);
const smoke = spawnSync(process.execPath, ['smoke.mjs'], {
    cwd: project,
    stdio: 'inherit',
    env: { ...process.env, R_LIBS: rlib, JOVIAN_NATIVE_DIR: '' }
});
// A CommonJS project can require() the package (Node 22.13+ loads the ES module).
writeFileSync(join(project, 'cjs-check.cjs'), `
const { SessionManager } = require('${PACKAGE}');
if (typeof SessionManager !== 'function') { console.error('require() did not return SessionManager'); process.exit(1); }
console.log('ok   CommonJS require()');
`);
const cjs = spawnSync(process.execPath, ['cjs-check.cjs'], { cwd: project, stdio: 'inherit' });

// By default the library prints nothing for a normal session: no debug/trace/info
// lines and none of the kernels' own start-up output.
writeFileSync(join(project, 'quiet-check.mjs'), `
import { SessionManager } from '${PACKAGE}';
const manager = new SessionManager();
try {
    const r = await manager.createSession({ kernelType: 'r' });
    r.on('error', () => {});
    await r.execute('1 + 1');
} finally {
    await manager.stopAll();
}
`);
const quiet = spawnSync(process.execPath, ['quiet-check.mjs'], {
    cwd: project,
    encoding: 'utf8',
    env: { ...process.env, R_LIBS: rlib, JOVIAN_NATIVE_DIR: '', JOVIAN_LOG_LEVEL: '', JOVIAN_KERNEL_OUTPUT: '' }
});
const noise = `${quiet.stdout}${quiet.stderr}`.split(/\r?\n/).filter((line) => /\[(trace|debug|info)\]|\[elara\]|\[carpo\]|\[callisto\]|\[themisto\]/.test(line));
if (quiet.status === 0 && noise.length === 0) {
    console.log('ok   quiet by default');
} else {
    console.error(`FAIL quiet by default (exit ${quiet.status}); noisy lines:\n${noise.slice(0, 5).join('\n')}\n${quiet.status === 0 ? '' : `${quiet.stdout}${quiet.stderr}`.slice(-600)}`);
}

// `themisto --notebook` finds the page beside itself.
const bin = join(project, 'node_modules', ...PACKAGE.split('/').slice(0, -1), `${PACKAGE.split('/').pop()}-${target}`, 'bin');
let page = '';
const server = spawn(join(bin, process.platform === 'win32' ? 'themisto.exe' : 'themisto'), ['--notebook', '--root-dir', project], { stdio: ['ignore', 'pipe', 'inherit'] });
try {
    const line = await new Promise((done, failed) => {
        server.once('error', failed);
        server.once('exit', (code) => failed(new Error(`themisto exited with ${code}`)));
        createInterface({ input: server.stdout }).on('line', (text) => text.includes('supervisorReady') && done(text));
        setTimeout(() => failed(new Error('themisto was not ready in 30 s')), 30_000).unref();
    });
    const { url, token } = JSON.parse(line);
    const get = async (path) => {
        const response = await fetch(new URL(path, url), { headers: { authorization: `Bearer ${token}` } });
        if (!response.ok) throw new Error(`${path}: ${response.status}`);
        return response.text();
    };
    const script = /src="\.\/(assets\/[^"]+\.js)"/.exec(await get('/notebook/'))?.[1];
    if (!script || (await get(`/notebook/${script}`)).length < 10_000) throw new Error('the page or its script is not there');
    page = 'ok';
    console.log('ok   themisto --notebook');
} catch (error) {
    console.error(`FAIL themisto --notebook: ${error.message}`);
} finally {
    server.kill();
    await new Promise((done) => server.exitCode === null && server.signalCode === null ? server.once('exit', done) : done());
}

// Nothing may have been installed into the scratch library: the kernel's own R
// code is built in.
let exitCode = smoke.status ?? 1;
if (cjs.status !== 0 || !page) exitCode = 1;
if (quiet.status !== 0 || noise.length > 0) exitCode = 1;
const installed = existsSync(rlib) ? readdirSync(rlib) : [];
if (installed.length > 0) {
    console.error(`FAIL the kernel installed R packages into the scratch R library: ${installed.join(', ')}`);
    exitCode = 1;
}
if (!process.env.JOVIAN_KEEP_SMOKE) rmSync(project, { recursive: true, force: true });
process.exit(exitCode);
