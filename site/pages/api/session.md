# `Session` and `Comm`

A `Session` is one running R, Python or Stata. You give it code, and it tells you what came of it.

```js
const session = await manager.createSession({ kernelType: 'python' });
session.on('error', () => {});                          // always
session.on('stdout', (text) => process.stdout.write(text));

const result = await session.execute('print("hi"); 1 + 1');
```

| To | Use |
|---|---|
| Run code | [`execute()`](#running-code), or [`submit()`](#submitcode-options-promisejob) to not wait |
| Stop code that runs | [`interrupt()`](#interruptoptions-promiseboolean) |
| Complete names, show help | [`complete()`, `inspect()`](#protocol-requests) |
| Show variables and tables | [`listVariables()`, `readTable()`](#variables-and-tables-r-python) |
| Work with R packages, R help, Shiny | [`session.r`](#r-packages-sessionr) |
| Read Stata's dataset | [`session.stata`](#the-stata-dataset-sessionstata) |
| See what was run | [`getHistory()`](#history) |
| Restart or stop | [`restart()`, `stop()`](#lifecycle) |
| Hear what happens | [Events](#events) |

## Running code

### `execute(code, options?): Promise<ExecutionResult>`

Runs `code`, and resolves when it has ended and all its output is there. Calls wait for each other: one runs at a time.

```js
const result = await session.execute('mean(x)', { timeout: 60_000 });
if (!result.success) console.log(result.error.message);
```

| Option | Default | |
|---|---|---|
| `timeout` | 30 000 | Milliseconds, from when the code starts. `0`: no limit. Then the code is interrupted, and `execute()` rejects |
| `interruptOnTimeout` | `true` | `false`: at the timeout, reject but let the code go on |
| `allowStdin` | `false` | Let the code [ask questions](../guides/interactive-input.md) |
| `stopOnError` | `false` | If this fails, skip the code that waits behind it. It resolves with `aborted: true` |
| `userExpressions` | | `{ name: 'code' }`: worked out after the code. See below |
| `silent` | `false` | No count and no history |
| `storeHistory` | `true` | Keep it in the kernel's history |

`result.output` has all messages of the code in order: text, results, plots, errors. [Run code and show its results](../guides/running-code.md) shows how to display each. The [types](types.md#executionresult) list every field.

**To get a value back**, ask for it by name:

```js
const { userExpressions } = await session.execute('x <- 21', { userExpressions: { double: 'x * 2' } });
console.log(userExpressions.double.data['text/plain']);      // [1] 42
```

### `submit(code, options?): Promise<Job>`

Runs `code` with nobody waiting for it. It goes on when your program ends. The options are those of `execute()`, but there is no timeout unless you set one.

```js
const job = await session.submit('fit <- slow_model(data)', { id: 'fit' });

// now, or in another program that attached to the session
const { status, output, error } = await session.job('fit').wait();
```

| Call | Does |
|---|---|
| `job.status()` | How it is now |
| `job.wait({ timeout? })` | Resolves when it has ended. Look at `status`: code that fails doesn't reject |
| `job.cancel()` | Interrupts it, or takes it out of the queue |
| `session.jobs()` | All of them, with the 200 newest that have ended |

`output` is as in a notebook file. See [`JobResult`](types.md#jobresult), and the guide [Long jobs](../guides/jobs.md).

### `interrupt(options?): Promise<boolean>`

Stops the running code, as Ctrl-C does. The session keeps its variables.

It resolves to `true` when the kernel got it, and `false` after 5 seconds without an answer (`{ timeout }` changes that). It never rejects. See [Interrupting](../guides/interrupting.md).

### `sendInputReply(value: string): void`

Answers an `'input_request'`. See [Interactive input](../guides/interactive-input.md).

## Protocol requests

```js
const { matches } = await session.complete('mea');       // [ 'mean', 'mean.Date', … ]
const { status } = await session.isComplete('mean(c(1,'); // 'incomplete'
const { found, data } = await session.inspect('mean');
console.log(data['text/plain']);                          // the help page
```

[A console or editor](../guides/console.md) uses them all.

| Method | Resolves with |
|---|---|
| `complete(code, cursorPos?, options?)` | `{ matches, cursor_start, cursor_end, metadata }` |
| `inspect(code, cursorPos?, detailLevel?, options?)` | `{ found, data, metadata }`: help as text, and as HTML in R |
| `isComplete(code)` | `{ status, indent? }`: `complete`, `incomplete`, `invalid` or `unknown` |
| `kernelInfo()` | The language and its version, the kernel and its version |
| `commInfo(targetName?)` | The open comms |
| `queryKernelHistory(options?)` | [What the kernel remembers](../guides/history.md#search-the-code) |
| `request(msgType, content?, { timeout? })` | The answer to any other [allowed request](../protocol.md#client--themisto) |

`cursorPos` is the end of the code unless you say otherwise.

They wait while code runs, **except** these:

| In | Answered at once |
|---|---|
| R | `complete()`, and `inspect()` of functions in packages ([by a second R](../kernels.md#completion-inspection-is_complete)) |
| Python | `complete()`, `inspect()`, `isComplete()` |
| Stata | `isComplete()` |

For suggestions as you type, pass `{ waitForCell: false }`. If the answer would have to wait, you get an empty one at once, with `metadata['jovian/busy']`.

They reject on an error, after 10 seconds, or when the session ends. `{ timeout }` changes the 10 seconds.

## Variables and tables (R, Python)

What a variables pane and a data viewer need:

```js
const variables = await session.listVariables();
const page = await session.readTable('mycars', { start: 1, count: 2 });
```

```js
// variables
[{ name: 'mycars', type: 'data.frame', size: '50 × 2', summary: '50 obs. of 2 variables', table: true }]

// page
{ name: 'mycars', rowCount: 50, start: 1, count: 2, rowLabels: null,
  columns: [{ name: 'speed', type: 'numeric' }, { name: 'dist', type: 'numeric' }],
  rows: [['4', '2'], ['4', '10']] }
```

| Method | Gives |
|---|---|
| `listVariables()` | `{ name, type, size, summary, table }` for each, at most 5000. `table`: whether `readTable()` can read it |
| `readTable(name, options?)` | `{ rowCount, columns, rowLabels, rows, … }`: `count` rows (100, at most 100 000) from row `start` (1). Values are text |

`readTable()` takes the name of a variable, not code. Both wait for running code. Names that start with a dot (R) or `_` (Python) are left out, and so are Python's modules.

The guide: [Variables and tables](../guides/data.md).

## R packages (`session.r`)

R sessions have `session.r`. For other kernels it is `undefined`.

```js
const [jsonlite] = await session.r.packagesInstalled(['jsonlite'], { jsonlite: '2.0' });
// { name: 'jsonlite', version: '2.0.0', installed: true }

if (!jsonlite.installed) {
    const { failed } = await session.r.installPackages(['jsonlite']);
    if (failed.length > 0) console.log('Not installed:', failed);
}
```

| Method | Does |
|---|---|
| `r.listPackages()` | Every installed package: `name`, `version`, `library`, `priority`, `loaded`, `attached` |
| `r.packagesInstalled(packages, minVersions?)` | Whether each is there, and new enough |
| `r.outdatedPackages(options?)` | Those with a newer version |
| `r.searchPackages(query, options?)` | Those whose name matches, at most `limit` (100) |
| `r.installPackages(packages, options?)` | Installs or updates them with what they need, into `options.lib` or the session's first library. `failed` and `warnings` say what went wrong. Progress comes as `'stdout'`. At most 30 minutes |
| `r.removePackages(packages, options?)` | Removes them |
| `r.loadedPackages()` | Those loaded now. `undefined` while code runs |

They look in `options.repos` first, then in the session's repositories. On Windows, a package that is loaded can't be replaced.

To install what your app needs before it starts, use [Installing packages](../guides/packages.md) instead.

## R help (`session.r`)

| Method | Gives |
|---|---|
| `r.helpUrl(topic, pkg?)` | The address of a help page, or `null` |
| `r.helpServer()` | `{ port, url }` of R's help, started if need be |

The pages load while the session is idle.

## Shiny (`session.r`)

### `r.createShiny(options): Promise<ShinyAppHandle>`

Starts an app, and resolves when it takes visitors:

```js
const app = await session.r.createShiny({ appDir: 'my-app' });
console.log(app.url);

await session.interrupt();      // stops the app
await app.done;
```

The session can do nothing else while the app runs. See the [options](types.md#shinyappoptions--shinyapphandle). To serve apps to visitors, use [Hosting](../guides/hosting.md).

## The Stata dataset (`session.stata`)

Stata sessions have `session.stata`, with the dataset in memory:

```js
const data = await session.stata.dataset();
const page = await session.stata.data({ start: 1, count: 50, variables: ['make', 'price'], formatted: true });
```

| Method | Gives |
|---|---|
| `stata.dataset()` | The `variables` with their types, formats and labels, `valueLabels`, `observations`, `filename`, `changed`, `frame` |
| `stata.data(options?)` | `count` observations (100, at most 100 000) from `start` (1). `rows[i][j]` is variable `variables[j]` of observation `start + i` |

Both wait for running code. Of each value label, the first 1000 values are given.

## History

| Method | Gives |
|---|---|
| `getHistory()` | What the session ran, with its output: the latest 200. At once |
| `queryKernelHistory(options?)` | The code only, as the kernel remembers it |

[History](../guides/history.md) shows both.

## Status

### `status(): Promise<SessionStatusInfo>`

How the session's process is, right now:

```js
const { status, pid, memoryBytes, heartbeat } = await session.status();
```

```js
{ status: 'ready', kernelType: 'r', executionState: 'idle', pid: 26232, memoryBytes: 92504960, connections: 1,
  heartbeat: { misses: 0, rttMs: 0.279, sinceLastPongMs: 31, hasPong: true }, … }
```

`status` is `'starting'`, `'ready'`, `'stopped'` or `'crashed'`. `heartbeat` says whether the kernel is **alive**:

| Field | |
|---|---|
| `misses` | Pings in a row without an answer. `0` is healthy |
| `rttMs` | How long the last answer took |
| `sinceLastPongMs` | How long ago that was |
| `hasPong` | `false` until the first answer |

It stays healthy while code runs. Whether the kernel is **free** is in `session.executionState`: `'idle'` or `'busy'`.

`heartbeat` is `null` for a session with no client. `status()` rejects when Themisto is gone, or doesn't know the session.

### Properties

| Property | |
|---|---|
| `executionState` | `'busy'`, `'idle'`, `'starting'`, or `undefined` before the first word |
| `isStopped` | `true` after a crash or a stop |
| `options` | What the session runs with |
| `info` | `{ sessionId, httpBase, wsBase }` |

## Lifecycle

```js
session.on('exit', async ({ reason }) => {
    console.log('It ended:', reason);
    await session.restart();                       // the same session, without its variables
});

await session.restart({ workingDirectory: '/projects/b' });
await session.stop();
```

| Method | |
|---|---|
| `restart(options?)` | A new kernel under the same id. Pass only the options that change; `undefined` clears one. Throws after `stop()` |
| `stop()` | Ends the session for good: asked first, by force after 2 seconds without an answer |
| `kill()` | Cuts the connection without telling Themisto. For a program on its way out |
| `ready()` | Resolves when the connection is open. `execute()` waits for it by itself |

[Session lifecycle](../guides/sessions-lifecycle.md) says what is kept and what is lost.

## Comms

`openComm(targetName, data?)` opens a line to code in R, and gives you a `Comm`. [Comms](../guides/comms.md) has examples.

| On a `Comm` | |
|---|---|
| `send(data?)` | Sends a message. Rejects when the comm is closed |
| `close(data?)` | Closes it |
| `id`, `targetName`, `closed` | |
| `'message'` event, `(data)` | R sent something |
| `'close'` event, `(data)` | It was closed. `data.reason` is `'kernel restarted'`, `'kernel exited'`, `'session stopped'` or `'connection lost'` when the session was the cause |

A comm that R opens arrives as the session's `'comm'` event.

For the raw messages there are `commOpen(targetName, data?, commId?)`, `commMsg(commId, data?)` and `commClose(commId, data?)`. They resolve with the id of the message they sent. The answers are the events `'comm_open'`, `'comm_msg'` and `'comm_close'`.

## Events

```js
session.on('result', (text) => console.log(text));
```

**What the code produces**

| Event | You get | When |
|---|---|---|
| `'stdout'`, `'stderr'` | `text` | Something was printed |
| `'result'` | `text` | A result or plot, as text |
| `'error'` | A `string` or `Error` | An error in the code. **Always listen** |
| `'input_request'` | `{ prompt, password }` | The code asks something. Answer with `sendInputReply()` |
| `'comm'` | `comm, data` | R opened a comm |
| `'ui'` | `{ method, params, reply? }` | R code asks your app something: see [below](#the-hosts-ui-ui-event) |
| `'debug_event'` | The event | The [debugger](../guides/debugging.md) says something |

**What happens to the session**

| Event | You get | When |
|---|---|---|
| `'exit'` | `{ reason }` | The kernel or the connection died. Never after `stop()` or `restart()` |
| `'restarted'` | | It has a new kernel |
| `'stopped'` | | `stop()` is done |
| `'requestError'` | `{ id, error }` | Themisto refused a message |

**Everything**

| Event | You get | When |
|---|---|---|
| `'message'` | [`JupyterMessage`](types.md#messages) | Any message from the kernel: [what comes back](../guides/running-code.md#what-comes-back) |
| `'*'` | `msgType, content` | The same |
| `'display_data'`, `'status'`, … | `content` | A message of that type |

## The host's UI (`'ui'` event)

R code that uses **rstudioapi** can talk to your app, as it does to RStudio: open a file, show a dialog, ask for a password.

```js
session.on('ui', ({ method, params, reply }) => {
    if (method === 'showQuestion') reply(confirm(params.message));
    else reply?.(null);
});
```

The guide: [R code that uses your app's windows](../guides/dialogs.md).

**Requests with a `reply` are questions**, and R waits until you call it. So answer every one. If you don't listen to `'ui'` at all, R gets a default answer at once.

| Questions | Answer with |
|---|---|
| `showPrompt`, `askForPassword` | A string |
| `showQuestion` | `true` or `false` |
| `getActiveDocumentContext`, `getSourceEditorContext` | `{ id, path, contents, selections: [{ start, end, text }] }` |
| `showDialog`, `documentSave`, `documentSaveAll`, `getActiveProject`, `readPreference` | |

| Notifications | With |
|---|---|
| `viewer` | `{ url, height }` |
| `navigateToFile` | `{ file, line, column }` |
| `insertText` | `{ ranges, text, id }`, lines and characters from 0 |
| `documentNew`, `setSelectionRanges`, `executeCommand`, `sendToConsole`, `restartSession`, `openProject`, `previewRd` | |

**Your own requests.** From R, `.elara.host_notify(method, params)` tells your app something. `.elara.host_ask(method, params, default = NULL)` asks, and returns the answer. They arrive as the same event, with the names you choose.

`JOVIAN_HOST_VERSION` and `JOVIAN_HOST_MODE` set what `rstudioapi::getVersion()` and `getMode()` say.
