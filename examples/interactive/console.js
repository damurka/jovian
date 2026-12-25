// A console for R, Python or Stata in your terminal: several lines, completion with Tab, help with ?name, Ctrl+C to
// stop the code, Ctrl+D to leave.
//   node examples/interactive/console.js python
import { createInterface } from 'node:readline';
import { SessionManager } from '../../dist/lib/index.js';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: process.argv[2] ?? 'r' });
session.on('error', () => {});                                 // shown below, from the result
session.on('stdout', (text) => process.stdout.write(text));
session.on('stderr', (text) => process.stderr.write(text));
session.on('result', (text) => console.log(text));

const { language_info: language } = await session.kernelInfo();
console.log(`${language.name} ${language.version}`);

const terminal = createInterface({
    input: process.stdin,
    output: process.stdout,
    prompt: '> ',
    completer(line, done) {
        session.complete(line, line.length, { waitForCell: false })
            .then(({ matches, cursor_start: start }) => done(null, [matches, line.slice(start)]), () => done(null, [[], line]));
    }
});

// input() and readline() ask, and the next line is the answer
let answering = false;
session.on('input_request', ({ prompt }) => {
    process.stdout.write(prompt);
    answering = true;
});

let code = '';
let running = false;

terminal.on('line', async (line) => {
    if (answering) {
        answering = false;
        return session.sendInputReply(line);
    }
    if (running) return;
    if (!code && line.startsWith('?')) {
        const { found, data } = await session.inspect(line.slice(1));
        console.log(found ? data['text/plain'] : 'No help for that.');
        return ask('> ');
    }

    code += (code && '\n') + line;
    // More lines to come? An empty one runs it in any case
    if (line && (await session.isComplete(code)).status === 'incomplete') return ask('+ ');

    running = true;
    const result = await session.execute(code, { timeout: 0, allowStdin: true });
    running = false;
    if (!result.success) console.error(result.error.message);
    ask('> ');
});

function ask(prompt) {
    if (prompt === '> ') code = '';
    terminal.setPrompt(prompt);
    terminal.prompt();
}

terminal.on('SIGINT', () => {
    if (running) return session.interrupt();
    console.log();
    ask('> ');
});
terminal.on('close', () => manager.stopAll());
ask('> ');
