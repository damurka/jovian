# TypeScript API reference

`SessionManager` starts sessions, finds them again and ends them. You need one in your program.

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

const result = await session.execute('1 + 1');
console.log(result.success, result.output[0].content.data['text/plain']);

await manager.stopAll();
```

```text
true [1] 2
```

| Looking for | Page |
|---|---|
| Starting and ending sessions, errors | This one |
| Running code, packages, variables, events | [`Session`](session.md) |
| Every option and result field | [Types](types.md) |
| Environment variables, logs, error names | [Settings](settings.md) |
| How to use all this in an app | [Run code and show its results](../guides/running-code.md) |

## `SessionManager`

| Method | Does |
|---|---|
| `createSession(options?)` | Starts R, Python or Stata, and gives you its [`Session`](session.md) when it is ready. See the [options](types.md#engineoptions) |
| `stopAll()` | Stops every session, and Themisto. **Without it your program never ends** |
| `killAll()` | The same by force, without waiting. For when `stopAll()` takes too long |
| `listSessions()` | Every session, with its status, process id and memory |
| `attachSession(sessionId)` | A `Session` for one that is running already |
| `detach()` | Leaves the sessions running and disconnects. Needs `persistent`, below |
| `savedHistories()`, `savedHistory(sessionId)` | What sessions ran, from [disk](../guides/history.md#on-disk) |
| `request(method, path, body?)` | Anything else of the [HTTP API](../protocol.md#2-themistos-http-api), such as `request('GET', '/hosting/apps')` |

Themisto, the program that runs the sessions, starts with your first session. It ends with your program, even one that crashes or is killed, unless you ask for [`persistent`](#sessions-that-outlive-your-process).

### Options

```js
const manager = new SessionManager({ logLevel: 'debug', warmKernels: 2 });
```

| Option | Default | |
|---|---|---|
| `persistent` | off | Sessions go on when your program ends: see [below](#sessions-that-outlive-your-process) |
| `warmKernels` | 0 | Kernels [started ahead](../guides/sessions-lifecycle.md#starting-faster-kernels-kept-warm) |
| `limits` | none | `{ memoryMb?, runningSeconds? }` for each session: see [Limits](../guides/server.md#limits) |
| `history` | off | `{ folder, days? }`: keep history [on disk](../guides/history.md#on-disk) |
| `apps` | | A folder of [Shiny apps](../guides/hosting.md) to serve |
| `busyHelper` | `true` | Complete names [while R is busy](../kernels.md#completion-inspection-is_complete) |
| `logLevel` | `'notice'` | How much is printed: `trace`, `debug`, `info`, `notice`, `warn`, `error` or `silent` |
| `logger` | | `(level, message, data?) => void`. Gets every message, in place of the console |
| `kernelOutput` | `false` | Print what the kernels themselves print. On for `debug` and `trace` |

**A manager for a server:**

```js
const manager = new SessionManager({
    limits: { memoryMb: 2000, runningSeconds: 600 },
    warmKernels: 2,
    history: { folder: 'history', days: 30 },
    logger: (level, message) => { if (level === 'error') console.error(message); }
});
```

**What is running?**

```js
for (const { sessionId, kernelType, status, pid, memoryBytes } of await manager.listSessions()) {
    console.log(sessionId, kernelType, status, pid, Math.round(memoryBytes / 1e6), 'MB');
}
```

```text
03a7b748-1dd7-4227-b5b8-f58a17c78ca8 r ready 26232 92 MB
```

### Sessions that outlive your process

With `persistent: true`, sessions go on when your program ends. The next one finds them with `listSessions()` and `attachSession()`: there is [an example](../guides/sessions-lifecycle.md#finding-a-session-again).

- To choose more: `persistent: { stateFile, idleShutdownMinutes }`.
- `stateFile` has the address and the token, and only you can read it. The default is `~/.jovian/supervisor.json`. What the kernels print goes to a `.log` beside it.
- Programs with the same `stateFile` share their sessions.
- With nobody connected, everything stops after `idleShutdownMinutes`: 60, unless you say otherwise.
- A Themisto that runs already keeps the `limits`, `warmKernels`, `history` and `apps` it was started with.

### Where the kernels come from

They are looked for in this order:

1. `$JOVIAN_NATIVE_DIR`
2. the installed package for your platform, `@damurka/jovian-<os>-<cpu>`
3. `dist/native/Release`, in a source checkout

If they are nowhere, `createSession()` rejects and says what it expected.

## Events

What a session does arrives as [events](session.md#events). Two matter in every program:

- **`'error'`: always listen.** Errors in R or Python code arrive here, and Node ends your program when nobody listens. The listener may do nothing: the error is in the result of `execute()` too.
- **`'exit'`**: the kernel died. [Restart it](../guides/sessions-lifecycle.md#crashes).

## Errors and timeouts

**Code with an error in it does not throw.** `execute()` resolves, with `success: false` and the `error`.

**`execute()` rejects** when the code could not run to its end:

| The message | Why |
|---|---|
| `Execution timed out after <n>ms` | The `timeout` ran out: 30 seconds, unless you say otherwise. The code was interrupted |
| `Queue cleared` | The session was stopped, restarted, or crashed |
| `The kernel was restarted by another client` | Another program did that. The session goes on |
| `Execution queue is full` | More than `queueSize` calls were waiting: 100, unless you say otherwise |
| `session not found` | Another program stopped the session |
| `invalid execute frame: …` | An option has the wrong type |

**The others**

- `complete()`, `inspect()`, `kernelInfo()` and the like reject after 10 seconds without an answer, or when the session ends.
- `interrupt()` never rejects. It gives `false` when there is no answer in 5 seconds.
- `restart()` throws after `stop()`: a stopped session is gone.
- `createSession()` rejects with the reason that R or Python gave. [Troubleshooting](../troubleshooting.md) explains them.
