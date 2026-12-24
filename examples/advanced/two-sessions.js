// Two sessions at once. The first is busy for five seconds; the second answers meanwhile, because each has an R process
// of its own. Jovian finds R itself. To use another one, set R_HOME.
import { SessionManager } from '../../dist/lib/index.js';

const manager = new SessionManager();

const rOptions = {
    rHome: process.env.R_HOME,
    rPath: process.env.R_PATH,
    rLibs: process.env.R_LIBS
};

async function runSession1(session) {
    session.on('stdout', (text) => process.stdout.write(`[Session 1] ${text}`));

    console.log('\n=== Session 1: starting a 5s blocking call ===');
    const start = Date.now();
    await session.execute('Sys.sleep(5); print("Session 1 done sleeping")');
    console.log(`[Session 1] finished after ${((Date.now() - start) / 1000).toFixed(1)}s`);
}

async function runSession2(session) {
    session.on('stdout', (text) => process.stdout.write(`[Session 2] ${text}`));

    console.log('\n=== Session 2: running quick calls concurrently with Session 1 ===');
    const start = Date.now();

    const helloResult = await session.execute('print("Hello from Session 2!")');
    console.log(`[Session 2] print() result: ${helloResult.success ? 'ok' : 'error'} (+${((Date.now() - start) / 1000).toFixed(1)}s)`);

    const mathResult = await session.execute('1 + 1');
    console.log(`[Session 2] 1 + 1 result: ${mathResult.success ? 'ok' : 'error'} (+${((Date.now() - start) / 1000).toFixed(1)}s)`);
}

// On Ctrl+C, ask the sessions to stop. One that is busy can't hear it, so after five seconds they are ended by force.
let shuttingDown = false;
process.on('SIGINT', async () => {
    if (shuttingDown) return;
    shuttingDown = true;
    console.log('\nShutting down...');

    const timeout = setTimeout(() => {
        console.log('Graceful shutdown timed out -- force-killing sessions.');
        manager.killAll();
        process.exit(0);
    }, 5000);

    await manager.stopAll();
    clearTimeout(timeout);
    process.exit(0);
});

const session1 = await manager.createSession(rOptions);
const session2 = await manager.createSession(rOptions);

await Promise.all([runSession1(session1), runSession2(session2)]);
await manager.stopAll();
