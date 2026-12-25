// A web page on top of R: the visitor chooses, R calculates, and the page shows it as it comes. Every browser has an R
// of its own, and nothing is needed but Jovian.
//   node examples/web-app/server.js     then open http://127.0.0.1:3000/
import { randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { SessionManager } from '../../dist/lib/index.js';

const MAX_VISITORS = 10;
const IDLE_MINUTES = 15;

const page = readFileSync(new URL('index.html', import.meta.url));
const manager = new SessionManager({ warmKernels: 1, limits: { memoryMb: 1000, runningSeconds: 60 } });
const visitors = new Map();          // cookie -> { session: a promise, used: when }

/** The R of this browser: the one it has, or a new one. */
function sessionOf(id) {
    let visitor = visitors.get(id);
    if (!visitor) {
        if (visitors.size >= MAX_VISITORS) throw new Error('Too many visitors just now. Try again later.');
        visitor = { session: start(id) };
        visitors.set(id, visitor);
    }
    visitor.used = Date.now();
    return visitor.session;
}

async function start(id) {
    try {
        const session = await manager.createSession({ kernelType: 'r' });
        session.on('error', () => {});                         // the page is told, from the message
        session.on('exit', () => visitors.delete(id));         // the next request gets a new one
        return session;
    } catch (error) {
        visitors.delete(id);
        throw error;
    }
}

// What the visitor chose becomes part of the code. So only what is expected may come through
const COLUMNS = ['speed', 'dist'];
function codeFor({ column, bars, title }) {
    const count = Number(bars);
    if (!COLUMNS.includes(column) || !Number.isInteger(count) || count < 1 || count > 50) throw new Error('Choose a column and 1 to 50 bars.');
    return `
        values <- cars[[${JSON.stringify(column)}]]
        for (step in 1:3) { cat("Step", step, "of 3\\n"); Sys.sleep(0.5) }
        hist(values, breaks = ${count}, col = "#b5552f", main = ${JSON.stringify(String(title).slice(0, 80))})
        summary(values)`;
}

async function run(id, request, response) {
    let body = '';
    for await (const chunk of request) if ((body += chunk).length > 10_000) throw new Error('Too much.');
    const code = codeFor(JSON.parse(body));
    const session = await sessionOf(id);

    // One line of JSON for each thing R says, as it says it
    response.writeHead(200, { 'content-type': 'application/x-ndjson', 'cache-control': 'no-store' });
    const tell = (message) => response.write(`${JSON.stringify(message)}\n`);
    const listener = ({ msgType, content }) => {
        if (['stream', 'execute_result', 'display_data', 'error'].includes(msgType)) tell({ type: msgType, ...content });
    };
    session.on('message', listener);
    try {
        await session.execute(code, { timeout: 60_000 });
    } catch (error) {
        tell({ type: 'failed', message: error.message });
    } finally {
        session.off('message', listener);
        response.end();
    }
}

const server = createServer(async (request, response) => {
    const known = /(?:^|; )visitor=([\w-]{36})/.exec(request.headers.cookie ?? '')?.[1];
    try {
        if (request.method === 'GET' && request.url === '/') {
            const cookie = known ? {} : { 'set-cookie': `visitor=${randomUUID()}; HttpOnly; SameSite=Strict; Path=/` };
            response.writeHead(200, { 'content-type': 'text/html; charset=utf-8', ...cookie }).end(page);
        } else if (request.method === 'POST' && request.url === '/run' && known) {
            await run(known, request, response);
        } else if (request.method === 'POST' && request.url === '/stop' && visitors.has(known)) {
            const session = await visitors.get(known).session;
            response.end(String(await session.interrupt()));
        } else {
            response.writeHead(404).end();
        }
    } catch (error) {
        if (!response.headersSent) response.writeHead(400, { 'content-type': 'text/plain; charset=utf-8' });
        response.end(error.message);
    }
});
server.listen(Number(process.env.PORT ?? 3000), '127.0.0.1', () => console.log(`http://127.0.0.1:${server.address().port}/`));

// Whoever left gives the memory back
setInterval(async () => {
    for (const [id, { session, used }] of visitors) {
        if (Date.now() - used < IDLE_MINUTES * 60_000) continue;
        visitors.delete(id);
        await (await session).stop();
    }
}, 60_000).unref();

for (const signal of ['SIGINT', 'SIGTERM']) {
    process.once(signal, async () => {
        await manager.stopAll();
        process.exit();
    });
}
