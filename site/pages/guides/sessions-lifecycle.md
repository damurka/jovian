# Session lifecycle

A session is one running R, Python or Stata, with its variables. Here you start one, restart it, bring it back after a crash, and find it again after your app reloads.

```mermaid
flowchart LR
    new(( )) -->|"createSession()"| ready([ready])
    ready -->|"the kernel ends or hangs"| crashed([crashed])
    crashed -->|"restart()"| ready
    ready -->|"stop()"| stopped([stopped])
    crashed -->|"stop()"| stopped
```

## Creating

```js
const session = await manager.createSession({
    kernelType: 'r',
    workingDirectory: '/projects/analysis',   // must exist
});
```

When this returns, the session is ready for code. If it can't start, it rejects and says why: see [Troubleshooting](../troubleshooting.md).

Create as many as you like. Each is a process of its own, so a long calculation in one doesn't hold up another.

## Stopping

```js
await session.stop();       // this session, for good
await manager.stopAll();    // every session, before your program ends
```

A stopped session can't be used or restarted. Create a new one instead.

In a web app, also stop the sessions of visitors who have left. [The web app](web-app.md) shows how.

## Restarting

Restart to get a clean R or Python. The session keeps its id and your event listeners.

```js
await session.restart();
```

To switch to another R at the same time, pass only what changes:

```js
await session.restart({ rHome: '/opt/R/4.6.0' });
```

| Kept | Gone |
|---|---|
| Options, such as the working directory | Variables and loaded packages |
| `getHistory()` | Code that was running or waiting: it rejects with `Queue cleared` |
| Your event listeners | Open [comms](comms.md): they emit `'close'` |

## Crashes

R or Python can die: a fault in a package's compiled code, or `quit()`. You are told at once, with the reason. Listen, and restart:

```js
session.on('exit', async ({ reason }) => {
    console.log('The session ended:', reason);
    await session.restart();                  // the same id, without its variables
});
```

- Code that was running or waiting rejects with `Queue cleared`.
- Until you restart it, `session.isStopped` is `true` and `execute()` rejects at once.
- A kernel that hangs takes about a minute to be noticed. Being busy is not hanging.
- `stop()` and `restart()` never cause an `'exit'`.

If the reason is `WebSocket connection to the supervisor closed unexpectedly`, Themisto itself has ended. Make a new `SessionManager`.

## Finding a session again

With `persistent`, sessions go on when your program ends. The next run finds them, variables and all:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager({ persistent: true });
const [running] = await manager.listSessions();
const session = running
    ? await manager.attachSession(running.sessionId)
    : await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
session.on('stdout', (text) => process.stdout.write(text));

await session.execute('runs <- if (exists("runs")) runs + 1 else 1; cat("Run", runs, "\\n")');

await manager.detach();                       // leave, and let the session go on
```

Run it three times:

```text
Run 1
Run 2
Run 3
```

Sessions that nobody uses stop by themselves after an hour. `stopAll()` ends them now. See [the details](../api/README.md#sessions-that-outlive-your-process).

For code that runs for hours, hand it over as [a job](jobs.md).

## Starting faster: kernels kept warm

Most of the wait in `createSession()` is R or Python starting. Have some started ahead:

```js
const manager = new SessionManager({ warmKernels: 2 });
```

The first session of a kind starts as usual. The next ones like it are there at once.

- "Like it" means the same options. Only the working directory may differ, unless it has an `.Rprofile` or `.Renviron`.
- Each waiting kernel uses memory: about 90 MB for R.
- It works for R and Python.

## How stopping works

`stop()` asks the kernel to end, and it gets **2 seconds** to answer. Once it has answered, it gets **12 seconds** to finish. After that it is ended by force, which is normal for one that is busy.

A `restart()` during another `restart()` waits for its turn, so clicking the button twice does no harm.
