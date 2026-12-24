// What broke Themisto or a kernel once: hostile requests, output that is not text, code that crashes, floods or forks.
import { test } from 'node:test';
import * as assert from 'node:assert';
import { spawnSync } from 'node:child_process';
import { existsSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { canRun, Socket, temporaryFolder, Themisto, THEMISTO, TOKEN } from './themisto.ts';

const skip = !canRun && 'themisto, elara or R is missing';
const posix = skip || (process.platform === 'win32' && 'POSIX only');

interface Ran {
    status: string;
    error?: string;
    output: { name?: string; text?: string; evalue?: string; data?: Record<string, string> }[];
}

const run = (server: Themisto, id: string, code: string) => server.json<Ran>(`/sessions/${id}/execute`, 'POST', { code, timeout: 30_000 });
const textOf = (ran: Ran, name = 'stdout') => ran.output.filter((o) => o.name === name).map((o) => o.text).join('');

/** The session still runs code, and answers what is asked beside it. */
async function works(server: Themisto, id: string, after: string): Promise<void> {
    assert.strictEqual(textOf(await run(server, id, 'base::cat(6 * 7)')), '42', after);
    assert.strictEqual((await server.fetch(`/sessions/${id}/variables`)).status, 200, after);
}

test('requests made to break the server', { skip }, async (t) => {
    const folder = temporaryFolder();
    writeFileSync(join(folder, 'deep.ipynb'), '['.repeat(200_000) + ']'.repeat(200_000));
    const server = await Themisto.start(['--jupyter', '--root-dir', folder]);
    t.after(() => server.stop());

    await t.test('JSON nested so deep that reading it overflows the stack', async () => {
        for (const deep of ['['.repeat(200_000), '{"a":'.repeat(200_000), `{"code":${'['.repeat(100_000)}${']'.repeat(100_000)}}`]) {
            assert.strictEqual((await server.fetch('/sessions', { method: 'POST', body: deep })).status, 400);
        }
        // (a bracket in a string is none)
        const response = await server.fetch('/api/contents/a.txt', { method: 'PUT', body: JSON.stringify({ type: 'file', format: 'text', content: '["\\'.repeat(5000) }) });
        assert.strictEqual(response.status, 201);
        assert.ok((await server.fetch('/api/contents/deep.ipynb')).status < 500);
    });

    await t.test('an endless address', async () => {
        assert.strictEqual((await server.fetch('/' + 'a'.repeat(5000))).status, 414);
        assert.strictEqual((await server.fetch('/api/contents/' + 'a/'.repeat(1500))).status, 404);
    });

    await t.test('a health check needs no token, and is told nothing but the version', async () => {
        const answer = await server.fetch('/api', { token: '' });
        assert.strictEqual(answer.status, 200);
        assert.deepStrictEqual(Object.keys(await answer.json()), ['version']);
        for (const path of ['/api/status', '/api/', '/api/contents', '/sessions']) assert.strictEqual((await server.fetch(path, { token: '' })).status, 401, path);
        assert.strictEqual((await server.fetch('/api', { token: '', method: 'POST' })).status, 401);
    });

    await t.test('a restart of no session', async () => {
        assert.strictEqual((await server.fetch('/sessions/none/restart', { method: 'POST' })).status, 404);
    });

    await t.test('a pipe in the folder, which nobody writes to', { skip: posix }, async () => {
        spawnSync('mkfifo', [join(folder, 'pipe')]);
        assert.strictEqual((await server.fetch('/api/contents/pipe')).status, 400);
        assert.strictEqual((await server.fetch('/api/contents/pipe', { method: 'PUT', body: '{"type":"file","format":"text","content":"x"}' })).status, 400);
    });
});

test('options that make no sense are refused, with a word why', { skip }, () => {
    const refused = (args: string[], why: RegExp) => {
        const ran = spawnSync(THEMISTO, args, { encoding: 'utf8', timeout: 20_000 });
        assert.strictEqual(ran.status, 1, `${args.join(' ')}: ${ran.stdout}${ran.stderr}`);
        assert.match(ran.stderr, why);
    };
    refused(['--max-sesions', '3'], /no option --max-sesions/);
    for (const port of ['99999', '-1', 'x', '80x', '']) refused(['--port', port], /--port/);
    for (const size of ['-1', '1e3', '99999999999999999999999']) refused(['--max-memory-mb', size], /--max-memory-mb/);
    refused(['--warm-kernels', '33'], /--warm-kernels/);
});

test('R code made to break its kernel', { skip }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());

    await t.test('what is not UTF-8: printed, thrown, as a value and as a name', async () => {
        const { sessionId } = await server.createR();
        for (const code of [
            'cat("a\\xffb\\n")',
            'writeLines(rawToChar(as.raw(c(0xff, 0xfe, 0x41))), useBytes = TRUE)',
            'message("\\xff\\xfe")',
            'x <- rawToChar(as.raw(c(0xff, 0x41))); x',
            'stop(rawToChar(as.raw(0xff)))',
            'l <- list("\\xff"); names(l) <- "\\xfe"; d <- data.frame(a = "\\xff"); f <- factor("\\xff")',
            'assign(rawToChar(as.raw(c(0xe9, 0x41))), 1)',
            'structure(1, class = "\\xff")'
        ]) {
            await run(server, sessionId, code);
            await works(server, sessionId, code);
        }
        assert.match(textOf(await run(server, sessionId, 'cat("a\\xffb")')), /^a.*b$/u);
    });

    await t.test('options that change how R asks for its next line', async () => {
        const { sessionId } = await server.createR();
        for (const code of ['options(prompt = "R> ")', 'options(prompt = "R> ", continue = "... ")', 'options(prompt = "\\xff")', 'options(echo = FALSE)', 'options(echo = TRUE, prompt = "> ", continue = "+ ")']) {
            await run(server, sessionId, code);
            await works(server, sessionId, code);
        }
        // and a question with the same words is still the code's own
        const asked = await run(server, sessionId, 'a <- readline("> "); cat("[", a, "]", sep = "")');
        assert.strictEqual(textOf(asked), '[]');
        assert.match(textOf(asked, 'stderr'), /allow/);
    });

    await t.test('code that asks for input until it gets some, where there is none', async () => {
        const { sessionId } = await server.createR();
        for (const code of ['while (TRUE) readline()', 'menu(c("a", "b"))', 'options(error = quote(recover())); stop("x")']) {
            assert.strictEqual((await run(server, sessionId, code)).status, 'error', code);
            await works(server, sessionId, code);
        }
    });

    await t.test('a print of the user\'s own', async () => {
        const { sessionId } = await server.createR();
        await run(server, sessionId, 'print <- c <- function(...) stop("mine"); paste <- 1');
        await works(server, sessionId, 'print()');
    });

    await t.test('a flood that nobody reads: the kernel waits, the server stays small, the end is not lost', { timeout: 120_000 }, async () => {
        const { sessionId } = await server.createR();
        const ran = await run(server, sessionId, 'x <- strrep("y", 1e6); for (i in 1:150) cat(x, "\\n"); cat("the end")');
        assert.strictEqual(ran.status, 'ok');
        assert.match(textOf(ran), /the end$/);
        await works(server, sessionId, 'the flood');
    });

    await t.test('a crash is said to be one', { skip: posix, timeout: 60_000 }, async () => {
        const { sessionId } = await server.createR();
        const ran = await run(server, sessionId, 'tools::pskill(Sys.getpid(), 11); Sys.sleep(20)');
        assert.strictEqual(ran.status, 'failed');
        assert.match(ran.error!, /ended|exited/);
        assert.strictEqual((await server.fetch(`/sessions/${sessionId}/restart`, { method: 'POST' })).status, 200);
        await works(server, sessionId, 'the restart');
    });

    await t.test('killed for want of memory', { skip: posix }, async () => {
        const { sessionId } = await server.createR();
        assert.match((await run(server, sessionId, 'tools::pskill(Sys.getpid(), 9); Sys.sleep(20)')).error!, /memory/);
    });

    await t.test('one that signals its whole process group: the server is not in it', { skip: posix }, async () => {
        const [a, b] = [await server.createR(), await server.createR()];
        assert.strictEqual((await run(server, a.sessionId, 'system("kill -9 0"); Sys.sleep(20)')).status, 'failed');
        await works(server, b.sessionId, 'the kill');
        // nor is what the server reads from, or its terminal, within reach
        assert.strictEqual(textOf(await run(server, b.sessionId, 'cat(length(system("cat", intern = TRUE)), system("true < /dev/tty", ignore.stderr = TRUE) != 0)')), '0 TRUE');
    });

    await t.test('children: what they print is the cell\'s, and their end does no harm', { skip: posix }, async () => {
        const { sessionId } = await server.createR();
        const ran = await run(server, sessionId, 'x <- parallel::mclapply(1:3, function(i) { cat(paste0("child ", i, " \\n")); message("on stderr"); i }, mc.cores = 3); sum(unlist(x))');
        assert.strictEqual(ran.status, 'ok', JSON.stringify(ran));
        for (const i of [1, 2, 3]) assert.match(textOf(ran), new RegExp(`child ${i} \n`));
        assert.strictEqual(textOf(ran, 'stderr').match(/on stderr/g)?.length, 3);
        assert.ok(ran.output.some((o) => o.data?.['text/plain'] === '[1] 6'));

        const long = await run(server, sessionId, 'x <- parallel::mclapply(1:2, function(i) cat(strrep("é", 1e5)), mc.cores = 2)');
        assert.strictEqual(textOf(long), 'é'.repeat(200_000));

        // a child that comes back to the top level is not a second kernel
        assert.strictEqual(textOf(await run(server, sessionId, 'p <- parallel:::mcfork(); cat("both "); if (!inherits(p, "masterProcess")) Sys.sleep(1)')), 'both both ');
        // children that end while the kernel waits for its next cell, each with a signal
        for (let i = 0; i < 10; i++) {
            await run(server, sessionId, 'f <- parallel::mcparallel(Sys.sleep(0.02)); system("sleep 0.02 &")');
            await new Promise((resolve) => setTimeout(resolve, 50));
            await works(server, sessionId, `child ${i}`);
        }
    });
});

test('Python\'s getpass asks the client, not the terminal the server was started from', { skip }, async (t) => {
    if (!existsSync(join(THEMISTO, '..', process.platform === 'win32' ? 'carpo.exe' : 'carpo'))) return t.skip('carpo is not built');
    const server = await Themisto.start();
    t.after(() => server.stop());
    if (!(await server.json('/runtimes/python')).chosen?.usable) return t.skip('no Python');
    const { sessionId } = await server.json('/sessions', 'POST', { kernelType: 'python' });
    // with nobody to ask
    assert.match(JSON.stringify(await run(server, sessionId, 'import getpass; getpass.getpass()')), /interactive input/);

    const client = new Socket(`${server.ws}/sessions/${sessionId}/messages?token=${TOKEN}`);
    await client.waitFor((frame) => frame.type === 'ready');
    client.send({ type: 'execute', id: 'ask', code: 'getpass.getpass("Key? ")', options: { allowStdin: true } });
    const asked = await client.waitFor((frame) => frame.msg_type === 'input_request', 'the question');
    assert.deepStrictEqual([asked.content.prompt, asked.content.password], ['Key? ', true]);
    client.send({ type: 'inputReply', value: 'sesame' });
    await client.finished('ask');
    assert.match(JSON.stringify(client.frames), /'sesame'/);
    await client.close();
});

test('a kernel that can not start says why', { skip: posix }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    const response = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r', rHome: '/no/such/R' }) });
    assert.strictEqual(response.status, 500);
    assert.match((await response.json()).error, /\/no\/such\/R/);
});

test('started by its name alone, from the PATH, it finds its kernels', { skip: posix }, async (t) => {
    const server = await Themisto.start([], { PATH: `${join(THEMISTO, '..')}:${process.env.PATH}` }, 'themisto');
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    await works(server, sessionId, 'the start');
});

test('too few open files for another session: that one is refused, the others go on', { skip: skip || (process.platform !== 'linux' && 'prlimit is Linux\'s') }, async (t) => {
    const server = await Themisto.start();
    t.after(() => server.stop());
    const { sessionId } = await server.createR();
    const pid = (server.ready as unknown as { pid: number }).pid;
    assert.strictEqual(spawnSync('prlimit', ['--pid', String(pid), '--nofile=80:']).status, 0);
    const response = await server.fetch('/sessions', { method: 'POST', body: JSON.stringify({ kernelType: 'r' }) });
    assert.strictEqual(response.status, 500);
    assert.match((await response.json()).error, /too many files/);
    await works(server, sessionId, 'the refusal');
});
