// One session: run some R, show what it prints, and stop.
// Jovian finds R itself. To use another one, set R_HOME.
import { SessionManager } from '../../dist/lib/index.js';

const manager = new SessionManager();

const session = await manager.createSession({
    rHome: process.env.R_HOME,
    rPath: process.env.R_PATH,
    rLibs: process.env.R_LIBS
});

session.on('stdout', (text) => process.stdout.write(text));

const result = await session.execute('print("Hello from R!"); 1 + 1');
console.log('success:', result.success);

// Ends the session, and Themisto with it. Without this, the program would never end.
await manager.stopAll();
