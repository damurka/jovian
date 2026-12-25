# Types

The options you give, and the results you get. TypeScript knows them all:

```ts
import type { EngineOptions, ExecutionResult } from '@damurka/jovian';
```

Names with an underscore, such as `cursor_start`, come from Jupyter as they are.

## `EngineOptions`

For `createSession()`. All are optional: Jovian finds your R, Python and Stata by itself.

```js
await manager.createSession({ kernelType: 'python', venvPath: '/projects/a/.venv', workingDirectory: '/projects/a' });
```

**For every kernel**

| Field | Default | |
|---|---|---|
| `kernelType` | `'r'` | `'r'`, `'python'`, `'stata'`, [`'ark'`](../kernels.md#ark-r-posits-kernel----experimental) or [`'jupyter'`](../kernels.md#any-installed-jupyter-kernel-kerneltype-jupyter) |
| `workingDirectory` | Themisto's | The folder the session starts in. It must exist |
| `queueSize` | 100 | How many `execute()` calls may wait |
| `limits` | none | `{ memoryMb?, runningSeconds? }`, at most [the manager's own](../guides/server.md#limits) |
| `logger` | the manager's | `(level, message, data?) => void` |
| `enableLogging`, `enableMetrics` | `false` | Print the start of every message, or messages a second |

**For R**

| Field | |
|---|---|
| `rHome` | Which R. `R RHOME` prints yours |
| `rLibs` | A library to look in first |
| `pandocPath` | The folder of pandoc |
| `rPath` | Windows: the folder of `R.dll`, if it isn't `<rHome>/bin/x64` |

**For Python**

| Field | |
|---|---|
| `pythonHome` | Which Python: a base installation, not a virtual environment |
| `venvPath` | A virtual environment whose packages the session can import |
| `pythonPath` | More folders to import from |

**For Stata**

| Field | |
|---|---|
| `stataHome` | The folder with Stata's program |
| `stataEdition` | `'mp'`, `'se'` or `'be'`, when there is more than one |

[R, Python and Stata environments](../guides/environments.md) has examples, and says how they are found.

## Execution

### `ExecutionOptions`

| Field | Type | Default | Meaning |
|---|---|---|---|
| `timeout` | number | 30 000 | Milliseconds, from when the code starts. `0`: no limit. It stops counting when the code asks for input. |
| `interruptOnTimeout` | boolean | true | At the timeout, stop the code. `false`: let it go on. |
| `allowStdin` | boolean | false | Permit `input()` / `readline()`. |
| `stopOnError` | boolean | false | If this fails, skip the code that waits behind it. It resolves `aborted`. |
| `userExpressions` | `Record<string, string>` | — | Expressions evaluated after the code, if it succeeded. |
| `silent` | boolean | false | No count, no history. |
| `storeHistory` | boolean | true | Record in the kernel's history (ignored when `silent`). |

### `ExecutionResult`

| Field | Type | Meaning |
|---|---|---|
| `success` | boolean | `true` iff the kernel's reply status was `ok`. |
| `output` | `JupyterMessage[]` | Every `stream` / `execute_result` / `display_data` / `update_display_data` / `clear_output` / `error` message the execution produced. |
| `error` | `Error?` | For a failed execution: the message; for an aborted one: `Execution aborted: an earlier execution failed with stopOnError`. |
| `executionCount` | number? | From the reply; absent for a silent execution. |
| `status` | `'ok'` \| `'error'` \| `'aborted'`? | The reply's own status. |
| `aborted` | `true`? | Present when skipped because of an earlier `stopOnError` failure, or when the kernel replied `aborted`. |
| `userExpressions` | `Record<string, UserExpressionResult>`? | Present when `userExpressions` were requested and evaluated. |

```typescript
type UserExpressionResult =
    | { status: 'ok'; data: Record<string, any>; metadata: Record<string, any> }
    | { status: 'error'; ename: string; evalue: string; traceback: string[] };
```

### `JobResult`

What `Job.status()` and `Job.wait()` resolve with:

| Field | |
|---|---|
| `id`, `code` | |
| `status` | `'queued'`, `'running'`, or how it ended (below) |
| `created`, `started?`, `ended?` | Milliseconds since 1970 |
| `output` | `JobOutput[]`, the outputs of a notebook file (nbformat 4) |
| `executionCount?`, `error?`, `userExpressions?`, `truncated?` | |

It ends as `'ok'`, `'error'`, `'aborted'` (skipped by `stopOnError`), `'cancelled'`, `'timeout'`, or `'failed'` (the kernel ended or was restarted).

`JobInfo`, which `Session.jobs()` lists, has neither `code` nor `output`.

### `ExecutionHistoryEntry`

One entry of `Session.getHistory()`.

| Field | |
|---|---|
| `code` | What ran |
| `executionCount?` | Its number |
| `time` | When, in milliseconds since 1970 |
| `messages` | `JupyterMessage[]`: what came of it |
| `truncated?` | `true` when it printed so much that the oldest text was dropped. About 500 000 bytes are kept |

### `ShinyAppOptions` / `ShinyAppHandle`

For [`r.createShiny()`](session.md#shiny-sessionr).

| Option | Default | |
|---|---|---|
| `appDir` | | The app's folder. Required |
| `port` | a free one | |
| `host` | `'127.0.0.1'` | |
| `env` | | Environment variables, set before the app starts |
| `launchBrowser` | `false` | |
| `readyTimeout` | 10 000 | How long the app may take to start, in milliseconds |

You get `{ host, port, url, done }`. `done` is a promise that resolves when the app stops.

## Session status

Returned by `Session.status()`.

### `SessionStatusInfo`

| Field | |
|---|---|
| `sessionId`, `kernelType` | |
| `status` | `'starting'`, `'ready'`, `'stopped'` or `'crashed'` |
| `workingDirectory` | Empty when the session was created without one |
| `pid` | `0` when the kernel is not running |
| `memoryBytes` | `null` where it can't be read |
| `heartbeat` | `HeartbeatInfo`, or `null` |

### `HeartbeatInfo`

`{ hasPong: boolean; rttMs: number; sinceLastPongMs: number; misses: number }`. What each means is under [`status()`](session.md#status-promisesessionstatusinfo).

## Protocol reply contents

| Type | Fields |
|---|---|
| `CompleteReplyContent` | `status`, `matches: string[]`, `cursor_start`, `cursor_end`, `metadata` |
| `InspectReplyContent` | `status`, `found: boolean`, `data`, `metadata` |
| `IsCompleteReplyContent` | `status: 'complete' \| 'incomplete' \| 'invalid' \| 'unknown'`, `indent?` |
| `KernelInfoReplyContent` | `status`, `protocol_version`, `implementation`, `implementation_version`, `language_info: { name, version, mimetype, file_extension, pygments_lexer?, codemirror_mode?, nbconvert_exporter? }`, `banner`, `help_links?` |
| `CommInfoReplyContent` | `status`, `comms: Record<string, { target_name: string }>` |
| `InterruptReplyContent` | `status` |
| `ShutdownReplyContent` | `status`, `restart: boolean` — the payload of the `'shutdown_reply'` event |

### History

```typescript
interface KernelHistoryOptions {
    histAccessType?: 'tail' | 'range' | 'search';   // default 'tail'
    output?: boolean;                               // default false (the kernel records no output today)
    raw?: boolean;                                  // default true
    n?: number;                                     // 'tail'/'search'; default 100
    session?: number; start?: number; stop?: number;    // 'range'
    pattern?: string; unique?: boolean;                 // 'search' (glob: * ?)
}
type KernelHistoryEntry = [session: number, lineNumber: number, input: string | [input: string, output: string]];
```

## Messages

```typescript
interface JupyterMessage<T = any> {
    topic: string;          // iopub: 'kernel_core.<kernel id>.<msg_type>'; shell/control: the msg_type
    msgType: string;
    channel: 'iopub' | 'shell' | 'stdin' | 'control';
    parentMsgId: string;    // the id of the request that caused it ('' for unsolicited messages)
    content: T;
    timestamp: number;      // client receive time, ms
    raw: string;            // the raw frame text
}
```

What `content` has depends on `msgType`:

| `msgType` | Type | Fields |
|---|---|---|
| `stream` | `StreamContent` | `name` (`'stdout'` or `'stderr'`), `text` |
| `execute_result` | `ExecuteResultContent` | `data`, `metadata`, `execution_count` |
| `display_data` | `DisplayDataContent` | `data`, `metadata` |
| `update_display_data` | `UpdateDisplayDataContent` | The same, and `transient.display_id` |
| `error` | `ErrorContent` | `ename`, `evalue`, `traceback` |
| `status` | `StatusContent` | `execution_state` |
| `execute_input` | `ExecuteInputContent` | `code`, `execution_count` |
| `input_request` | `InputRequestContent` | `prompt`, `password` |
| `clear_output` | `ClearOutputContent` | `wait` |
| `comm_open`, `comm_msg`, `comm_close` | `CommOpenContent`, … | `comm_id`, `data` |

`data` has one entry for each form of the result, such as `'text/plain'`, `'text/html'` or `'image/png'` (in base64).

`ExecutionState` = `'busy' | 'idle' | 'starting'`. `LogLevel` = `'trace' | 'debug' | 'info' | 'notice' | 'warn' | 'error'`.
