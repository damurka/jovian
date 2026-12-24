# Debugging R code

Stop R code at a line, look at its variables, and step on.

**In JupyterLab or VS Code** you need nothing from this page. [Install the R kernel there](jupyter.md), and use the debugger of the notebook.

**In your own app**, read on. You send requests of the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/), the one VS Code uses, and R answers.

## Stop at a breakpoint

This stops at line 2, shows the variables, and lets the code go on. Save it as `debug.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
const debug = async (command, args) => (await session.debugRequest(command, args)).body;

const code = 'x <- 20\ny <- x + 1\ny * 2';

// 1. Start, and say where to stop
await debug('initialize', { adapterID: 'r' });
await debug('attach');
const { sourcePath } = await debug('dumpCell', { code });
await debug('setBreakpoints', { source: { path: sourcePath }, breakpoints: [{ line: 2 }] });
await debug('configurationDone');

// 2. When it stops, look around and go on
session.on('debug_event', async ({ event }) => {
    if (event !== 'stopped') return;
    const { stackFrames } = await debug('stackTrace', { threadId: 1 });
    console.log('stopped at line', stackFrames[0].line);
    const { scopes } = await debug('scopes', { frameId: stackFrames[0].id });
    const { variables } = await debug('variables', { variablesReference: scopes[0].variablesReference });
    for (const { name, value } of variables) console.log(name, '=', value);
    await debug('continue', { threadId: 1 });
});

// 3. Run the code
await session.execute(code, { timeout: 0 });
await debug('disconnect');
await manager.stopAll();
```

```text
stopped at line 2
x = 20
```

To step instead of going on, send `next` (the next line), `stepIn` (into the function) or `stepOut` (out of it).

## Requests

| To | Send |
|---|---|
| Start and end | `initialize`, `attach`, `configurationDone`, `disconnect` |
| Say where to stop | `dumpCell` for the file of a cell, then `setBreakpoints` |
| Go on | `continue`, `next`, `stepIn`, `stepOut` |
| Stop code that runs | `pause` |
| See where it is | `stackTrace` |
| See variables | `scopes`, then `variables`. Lists and long vectors can be opened |
| Work out an expression | `evaluate`, with a `frameId` or in the global environment |
| Read more | `debugInfo`, `source`, `threads`, `inspectVariables` |

The events are `initialized`, `stopped` and `continued`. The `reason` of `stopped` is `breakpoint`, `step` or `pause`.

## Good to know

- R answers these requests while code runs, and while it is stopped.
- `interrupt()` at a breakpoint ends the cell.
- `disconnect` clears the breakpoints, and a stopped cell goes on.
- With no debugger attached, `browser()` in R code asks its question as [interactive input](interactive-input.md).
- A notebook app may work out a cell's file itself: `tmpFilePrefix`, then the Murmur2 hash of the code with `hashSeed`, then `tmpFileSuffix`. All three are in `debugInfo`.
