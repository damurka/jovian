// Nothing is left behind when a program ends without a word: Themisto with the program that started it, and the kernels
// with Themisto (that one for each signal: server.test.ts).
import { test } from 'node:test';
import * as assert from 'node:assert';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import type { Writable } from 'node:stream';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { canRun, ELARA, R_HOME, temporaryFolder, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const library = pathToFileURL(join(import.meta.dirname, '..', '..', 'dist', 'lib', 'index.js')).href;

const alive = (pid: number): boolean => {
    try {
        return process.kill(pid, 0);
    } catch {
        return false;
    }
};
async function gone(pids: number[], seconds: number): Promise<number[]> {
    for (let i = 0; i < seconds * 10 && pids.some(alive); i++) await new Promise((resolve) => setTimeout(resolve, 100));
    return pids.filter(alive);
}

/** A program of its own that uses the library: starts a session, busy or not, says the process ids, and waits. */
async function program(options: object, code: string): Promise<{ kill: () => void; supervisor: number; kernel: number }> {
    const script = `
        const { SessionManager } = await import(${JSON.stringify(library)});
        const manager = new SessionManager(${JSON.stringify(options)});
        const session = await manager.createSession({ rHome: ${JSON.stringify(R_HOME)} });
        const [{ pid: kernel }] = await manager.listSessions();
        if (${JSON.stringify(code)}) void session.execute(${JSON.stringify(code)}, { timeout: 0 }).catch(() => undefined);
        const { pid: supervisor } = await manager.supervisor.endpoint();
        setTimeout(() => console.log(JSON.stringify({ supervisor, kernel })), 300);
        setInterval(() => undefined, 1000);`;
    const child = spawn(process.execPath, ['--input-type=module', '-e', script], { stdio: ['ignore', 'pipe', 'inherit'], windowsHide: true });
    const said = await new Promise<string>((resolve, reject) => {
        createInterface({ input: child.stdout }).once('line', resolve);
        child.once('exit', (exit) => reject(new Error(`the program ended with ${exit}`)));
    });
    return { kill: () => child.kill('SIGKILL'), ...JSON.parse(said) as { supervisor: number; kernel: number } };
}

for (const [what, code] of [['idle', ''], ['busy', 'repeat {}']]) {
    test(`a program that is killed takes Themisto and its ${what} kernel along`, { skip, timeout: 60_000 }, async () => {
        const { kill, supervisor, kernel } = await program({}, code!);
        assert.ok(alive(supervisor) && alive(kernel));
        kill();
        const left = await gone([supervisor, kernel], 15);
        for (const pid of left) process.kill(pid, 'SIGKILL');
        assert.deepStrictEqual(left, []);
    });
}

test('with `persistent`, Themisto and its sessions stay', { skip, timeout: 60_000 }, async () => {
    const { kill, supervisor, kernel } = await program({ persistent: { stateFile: join(temporaryFolder(), 'supervisor.json') } }, '');
    kill();
    const left = await gone([supervisor, kernel], 3);
    for (const pid of left) process.kill(pid, 'SIGKILL');
    assert.deepStrictEqual(left.sort(), [supervisor, kernel].sort());
});

test('--end-with-stdin: for a program in any language that starts Themisto', { skip, timeout: 60_000 }, async () => {
    const child = spawn(THEMISTO, ['--end-with-stdin'], { env: { ...process.env, JOVIAN_SUPERVISOR_TOKEN: TOKEN }, stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true });
    const ended = new Promise<number | null>((resolve) => child.once('exit', resolve));
    const { httpPort } = JSON.parse(await new Promise<string>((resolve) => createInterface({ input: child.stdout }).once('line', resolve))) as { httpPort: number };
    const headers = { authorization: `Bearer ${TOKEN}` };
    const made = await fetch(`http://127.0.0.1:${httpPort}/sessions`, { method: 'POST', headers, body: JSON.stringify({ kernelType: 'r', rHome: R_HOME }) });
    const { pid } = await made.json() as { pid: number };
    assert.ok(alive(pid));
    child.stdin.write('what is written there means nothing');
    await new Promise((resolve) => setTimeout(resolve, 500));
    assert.strictEqual(child.exitCode, null);
    child.stdin.end();
    assert.strictEqual(await ended, 0);
    assert.deepStrictEqual(await gone([pid], 5), []);
});

// What macOS depends on (Linux ends the kernel by itself, before this could): the kernel alone, with a pipe from here.
test('a kernel ends when the pipe from its supervisor does, with what it started', { skip: skip || (process.platform === 'win32' && 'a job object does it there'), timeout: 60_000 }, async () => {
    const folder = temporaryFolder();
    const file = join(folder, 'connection.json');
    const pids = join(folder, 'pids');
    const profile = join(folder, 'profile.R');
    const ports = Object.fromEntries(['shell', 'control', 'stdin', 'iopub', 'hb'].map((name, i) => [`${name}_port`, 47_310 + i]));
    writeFileSync(file, JSON.stringify({ transport: 'tcp', ip: '127.0.0.1', signature_scheme: 'hmac-sha256', key: 'k', ...ports }));
    writeFileSync(profile, `system("sleep 60 > /dev/null 2>&1 & echo $! > '${pids}'; echo \\"<$JOVIAN_PARENT_PIPE>\\" >> '${pids}'")\n`);
    const variable = process.platform === 'darwin' ? 'DYLD_LIBRARY_PATH' : 'LD_LIBRARY_PATH';
    const kernel = spawn(ELARA, ['-f', file, '--r-home', R_HOME!], {
        env: { ...process.env, JOVIAN_PARENT_PIPE: '3', R_PROFILE_USER: profile, [variable]: `${R_HOME}/lib` },
        stdio: ['ignore', 'ignore', 'inherit', 'pipe'],
        detached: true // (the first of its own process group, as Themisto starts it)
    });
    const signal = new Promise<string | null>((resolve) => kernel.once('exit', (_code, by) => resolve(by)));
    for (let i = 0; i < 200 && !(existsSync(pids) && readFileSync(pids, 'utf8').includes('>')); i++) await new Promise((resolve) => setTimeout(resolve, 100));
    const [started, seen] = readFileSync(pids, 'utf8').trim().split('\n');
    assert.strictEqual(seen, '<>', 'the pipe is not for the programs it starts');
    assert.ok(alive(Number(started)) && kernel.exitCode === null);
    (kernel.stdio[3] as Writable).destroy();
    assert.strictEqual(await signal, 'SIGKILL');
    assert.deepStrictEqual(await gone([Number(started)], 5), []);
});
