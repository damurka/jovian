// Installing packages through the supervisor, for real: an R package from a repository made here, and a Python
// environment with a package from PyPI (when it can be reached).
import { test } from 'node:test';
import * as assert from 'node:assert';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import {
    ensurePythonEnvironment, ensurePythonPackages, listPythonInstallations, PACKAGES_IN_USE, SessionManager, venvPython, type RPackageProgress
} from '../../dist/lib/index.js';
import { canRun, R_HOME, temporaryFolder } from './themisto.ts';

const WINDOWS = process.platform === 'win32';

/** Puts version `version` of a package of nothing into a repository: its source, and an index of no binaries (which R wants to see). */
function publish(repository: string, name: string, version: string): void {
    const contrib = join(repository, 'src', 'contrib');
    const source = join(temporaryFolder(), name);
    mkdirSync(contrib, { recursive: true });
    mkdirSync(join(source, 'R'), { recursive: true });
    writeFileSync(join(source, 'DESCRIPTION'), `Package: ${name}\nVersion: ${version}\nTitle: A Test\nDescription: Nothing.\nLicense: MIT\nAuthor: Nobody\nMaintainer: Nobody <nobody@example.com>\n`);
    writeFileSync(join(source, 'NAMESPACE'), 'export(answer)\n');
    writeFileSync(join(source, 'R', 'answer.R'), `answer <- function() "${version}"\n`);
    const rscript = join(R_HOME!, 'bin', WINDOWS ? 'Rscript.exe' : 'Rscript');
    const quoted = (path: string) => JSON.stringify(path.replace(/\\/g, '/'));
    execFileSync(rscript, ['--vanilla', '-e', `setwd(${quoted(contrib)}); unlink(Sys.glob("*.tar.gz")); tools::Rcmd(c("build", ${quoted(source)})); tools::write_PACKAGES(".", type = "source"); `
        + `binaries <- sub("^file://", "", contrib.url(${quoted(`file://${repository}`)}, "binary")); dir.create(binaries, recursive = TRUE, showWarnings = FALSE); file.create(file.path(binaries, "PACKAGES"))`], { stdio: 'pipe' });
}

test('R packages: installed once, updated when no session uses them, new sessions held meanwhile', { skip: !canRun, timeout: 95_000 }, async () => {
    const manager = new SessionManager();
    const repository = temporaryFolder();
    const library = temporaryFolder();
    const name = 'jovian.test.pkg';
    publish(repository, name, '1.0');
    // (R reads a file:// address as it is: the ~ of a Windows short name must stay one)
    const repos = [pathToFileURL(repository).href.replaceAll('%7E', '~')];
    const lines: string[] = [];
    const phases: string[] = [];
    const options = {
        rHome: R_HOME!, libraries: [library],
        onOutput: (line: string) => { lines.push(line); },
        onProgress: (progress: RPackageProgress) => { phases.push(progress.phase); }
    };
    try {
        const first = await manager.ensureRPackage({ name, repos }, options);
        assert.deepStrictEqual([first.version, first.installed, first.offline], ['1.0', [name], false], lines.join('\n'));
        assert.ok(existsSync(join(library, name)));
        assert.ok(phases.includes('installing'), JSON.stringify(phases));
        assert.deepStrictEqual((await manager.ensureRPackage({ name, repos }, options)).installed, []);

        const app = await manager.createSession({ rHome: R_HOME!, rLibs: library });
        assert.ok((await app.execute(`library(${name})`)).success);
        assert.ok((await app.loadedRPackages())?.includes(name));
        assert.deepStrictEqual((await manager.listSessions()).map((s) => s.sessionId), [app.info.sessionId], 'the packages session is the supervisor\'s own');

        publish(repository, name, '2.0');
        await assert.rejects(manager.ensureRPackage({ name, repos, update: true }, { ...options, whenInUse: 'defer' }),
            (e: Error & { sessions?: string[] }) => e.name === PACKAGES_IN_USE && e.sessions?.[0] === app.info.sessionId);

        const update = manager.ensureRPackage({ name, repos, update: true }, options);
        update.catch(() => { /* awaited below */ });
        for (let i = 0; i < 100 && !phases.includes('waiting'); i++) await new Promise((r) => setTimeout(r, 100));
        assert.ok(phases.includes('waiting'), lines.join('\n'));
        await app.stop();
        const second = await update;
        assert.deepStrictEqual([second.previousVersion, second.version], ['1.0', '2.0']);
        const after = await manager.createSession({ rHome: R_HOME!, rLibs: library });
        const said = await after.execute(`${name}::answer()`);
        assert.ok(JSON.stringify(said.output).includes('2.0'));
    } finally {
        await manager.stopAll();
    }
});

test('Python: an environment is made, and packages go into it, with and without a supervisor', { skip: !canRun, timeout: 95_000 }, async (t) => {
    const [python] = await listPythonInstallations();
    if (!python) return t.skip('no Python');
    const manager = new SessionManager();
    const venv = join(temporaryFolder(), 'env');
    try {
        const lines: string[] = [];
        const say = (line: string) => { lines.push(line); };
        await manager.ensurePythonEnvironment(python.executable, venv, say);
        assert.ok(existsSync(venvPython(venv)), lines.join('\n'));
        const said = lines.length;
        await ensurePythonEnvironment(python.executable, venv, say);
        assert.strictEqual(lines.length, said, 'it is there: left alone');

        await assert.rejects(ensurePythonPackages(join(venv, 'no-python-here'), { name: 'six' }), /.+/);
        const online = await fetch('https://pypi.org/simple/six/', { method: 'HEAD' }).then((r) => r.ok, () => false);
        if (!online) return t.skip('PyPI is not reachable: installing is not tested');
        const installed = await manager.ensurePythonPackages(venv, { name: 'six', minVersion: '1.10' }, { onOutput: say });
        assert.ok(installed.changed && installed.version, lines.join('\n'));
        const again = await ensurePythonPackages(venvPython(venv), { name: 'six', minVersion: '1.10' }, { onOutput: say });
        assert.deepStrictEqual([again.changed, again.version], [false, installed.version]);
    } finally {
        await manager.stopAll();
    }
});
