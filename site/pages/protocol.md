# Protocol reference

Everything you can send to Themisto, and what comes back. Use it to write a client in another language, or to look something up. In JavaScript, [`Session`](api/session.md) does all of this for you.

**New to it?** [A wrapper in another language](guides/writing-a-wrapper.md) takes you from `curl` to a full client. Then come back here.

| You want to | Go to |
|---|---|
| Create, stop and restart sessions | [HTTP: sessions](#post-sessions--create) |
| Run code with HTTP alone | [`/execute` and `/jobs`](#post-sessionsidexecute-and-jobs) |
| Run code and get output as it comes | [The WebSocket](#3-themistos-websocket-api) |
| Ask for variables, tables, history | [Asking a session](#asking-a-session) |
| Install packages | [`/installs`](#post-installswhat) |
| Know which Jupyter messages a kernel takes | [Jupyter messages](#1-jupyter-messages-the-kernels-support) |

## 1. Jupyter messages the kernels support

The kernels speak [Jupyter's messaging protocol](https://jupyter-client.readthedocs.io/en/stable/messaging.html), version **5.6**.

| Message | Channel | Good to know |
|---|---|---|
| `execute_request` | shell | Takes `code`, `silent`, `store_history`, `allow_stdin`, `stop_on_error`, `user_expressions` |
| `complete_request` | shell | |
| `inspect_request` | shell | `detail_level` makes no difference |
| `is_complete_request` | shell | |
| `kernel_info_request` | shell | |
| `history_request` | shell | `tail`, `range` or `search`: see [History](guides/history.md#search-the-code) |
| `comm_info_request` | shell | |
| `comm_open`, `comm_msg`, `comm_close` | shell, and iopub from the kernel | R only: see [Comms](guides/comms.md) |
| `interrupt_request` | control | Answered **while code runs** |
| `shutdown_request` | control | The answer repeats `restart` |
| `input_request`, `input_reply` | stdin | Only with `allow_stdin: true` |
| `debug_request` | control | R only: see [Debugging](guides/debugging.md) |

On iopub they send `status`, `execute_input`, `stream`, `display_data`, `update_display_data`, `clear_output`, `execute_result`, `error`, `comm_*`, `shutdown`, `interrupt` and `iopub_welcome`. **Every** request has its own `busy` and `idle`, not only running code.

### `execute_request` details

- **`user_expressions`** are worked out after the code, if it succeeded. Each gives `{"status": "ok", "data", "metadata"}` or `{"status": "error", "ename", "evalue", "traceback"}`.
- **`silent`**: no `execute_input`, no number, no history.
- **`stop_on_error`**: if it fails, requests that wait behind it end as `aborted`.
- **The reply's `status`** is `ok`, `error` or `aborted`.

### Printed text comes in pieces

Text that is printed fast is gathered: one `stream` message about every 50 ms, or at 16 KB. The first text after a pause goes out at once. This makes a flood of output about 70 times faster.

- A word may be split over two messages. To search the text, put it together first.
- `stdout` and `stderr` are never in one message.
- The order is kept. Text goes out before a plot, an error, a question or a reply that follows it.

<details>
<summary>Change it, and what we measured</summary>

Set `JOVIAN_STREAM_FLUSH_MS` and `JOVIAN_STREAM_FLUSH_BYTES` where the kernel starts. With Elara on Windows, 20 000 lines at once, or a line every 100 ms:

| Setting | All at once | Messages | Delay of a line: median, longest |
|---|---|---|---|
| Nothing gathered | 50 000 lines: 17.7 s | about 5 a line | |
| 10 ms, 4 KB | 167 ms | 59 | 10, 20 ms |
| **50 ms, 16 KB: as it is** | **166 ms** | **15** | **12, 19 ms** |
| 250 ms, 256 KB | 176 ms | 1 | 144, 266 ms |

</details>

### How each kernel implements the language-specific requests

<details>
<summary>For those who change a kernel</summary>

| Request | Elara (R) | Carpo (Python) | Callisto (Stata) |
|---|---|---|---|
| execute | `.jv.call("execute", …)` | `__carpo_run(code, globals)` | A temporary do-file, `include`d |
| complete | `utils:::.completeToken` | `rlcompleter` | Mata |
| inspect | R's help, class and printed form | `inspect.signature`, docstring | `describe`, `summarize`, `which` |
| is_complete | `R_ParseVector` | `codeop.compile_command` | Open `{`, `/*` or `///` |
| interrupt | `R_interrupts_pending`, `UserBreak` | SIGINT | `StataSO_SetBreak()` |
| `implementation` | `xr` | `carpo` | `callisto` |
| `language_info.name` | `R` | `python` | `stata` |

</details>

## 2. Themisto's HTTP API

When Themisto is ready, it prints one line:

```json
{"type":"supervisorReady","httpPort":51662,"wsPort":58722,"token":"<64 hex digits>","pid":4242}
```

Send JSON to `http://127.0.0.1:<httpPort>`, with the token:

```bash
curl -H "Authorization: Bearer $TOKEN" http://127.0.0.1:$PORT/sessions
```

Errors are `{"error": "<message>"}`.

As [a server](guides/server.md), Themisto has one port for everything, and paths start with `--base-url`. The line then has a `url` too.

### Access

**Every request needs the token.** Without it you get **401**, or close code **4401** on a WebSocket.

| On | Send |
|---|---|
| HTTP | `Authorization: Bearer <token>`, or Jupyter's `token <token>` |
| WebSocket | The same header, or `?token=<token>` |

**Web pages are refused**, also with the token: a request with an `Origin` header gets **403**, or close code **4403**. Pages that [`--allow-origin`](guides/server.md#web-pages) names may connect.

The token is new at every start. To choose it, set `JOVIAN_SUPERVISOR_TOKEN` before Themisto starts. Why a token at all? The API runs code, and other programs on the same computer could reach it.

<details>
<summary>More command-line options</summary>

[The server guide](guides/server.md#all-options) has those you need. These are for programs that start Themisto, and for tests:

| Option | |
|---|---|
| `--kernel-exe`, `--python-kernel-exe`, `--stata-kernel-exe` | Where the kernels are |
| `--registration-ip` | Where kernels report |
| `--idle-shutdown-minutes <n>` | End after this long with no client and nothing running |
| `--end-with-stdin` | End when standard input does: with the program that holds the other end of it |
| `--no-busy-helper` | No [second R](kernels.md#completion-inspection-is_complete) |
| `--no-auth` | No token. For tests only |

</details>

### `POST /sessions` — create

```bash
curl -H "Authorization: Bearer $TOKEN" -d '{"kernelType":"r"}' http://127.0.0.1:$PORT/sessions
```

You may leave out everything:

| Field | |
|---|---|
| `kernelType` | `"r"` if left out, `"python"`, `"stata"` or `"ark"` |
| `kernelName` | A kernel by its name instead, such as `"python3"`: see `GET /kernelspecs` |
| `workingDirectory` | Must exist |
| `rHome`, `rLibs`, `rPath`, `pandocPath` | [For R](guides/environments.md#r) |
| `pythonHome`, `venvPath`, `pythonPath` | [For Python](guides/environments.md#python) |
| `stataHome`, `stataEdition` | [For Stata](guides/environments.md#stata) |
| `arkPath` | For Ark |
| `queueSize` | How many cells may wait. 100 |
| `limits` | `{"memoryMb", "runningSeconds"}`, at most [Themisto's own](guides/server.md#limits) |
| `busyHelper` | `false`: no [second R](kernels.md#completion-inspection-is_complete) |

| Answer | |
|---|---|
| **200** | The session, below |
| **400** | Not JSON, or a field of the wrong type |
| **429** | The user has as many sessions as allowed |
| **500** | It didn't start. The error says why |

It waits while an install replaces packages that the session would use.

**A session object:**

| Field | |
|---|---|
| `sessionId`, `kernelType`, `workingDirectory`, `pid` | |
| `status` | `starting`, `ready`, `stopped` or `crashed` |
| `executionState` | What the kernel last said: `starting`, `idle`, `busy` |
| `connections` | How many clients it has |
| `memoryBytes` | `null` when it can't be told |
| `heartbeat` | `{"hasPong", "rttMs", "sinceLastPongMs", "misses"}`, or `null` without a client. See [Status](api/session.md#status-promisesessionstatusinfo) |
| `options` | What it was created with, and what was found |

### `GET /sessions` and `GET /sessions/:id`

`{"sessions": [ … ]}`, and one session. **404** when there is no such session.

### `DELETE /sessions/:id` — stop

Asks the kernel to end, and ends it by force after 2 seconds without an answer. **200** `{"sessionId", "status": "stopped"}`. The id is gone for good.

### `POST /sessions/:id/restart` — restart

A new kernel under the **same id**. Clients stay connected.

- **Without a body**, the options stay as they are.
- **With a body**, it replaces *all* options. What you leave out is empty. (The JavaScript library merges them for you.)

### `POST /sessions/:id/execute` and `/jobs`

Run code with HTTP alone:

```bash
curl -H "Authorization: Bearer $TOKEN" -d '{"code":"mean(1:10)"}' http://127.0.0.1:$PORT/sessions/$ID/execute
```

The body is `code`, with the [options of an `execute` frame](#client--themisto), and an `id` of your own if you like (**409** when it is taken).

| Request | Answers |
|---|---|
| `POST …/execute` | When the code has ended, with the job |
| `POST …/execute` with `"stream": true` | A line of JSON for each thing that happens |
| `POST …/jobs` | At once, **202** |
| `GET …/jobs` | All jobs, without code and output |
| `GET …/jobs/:job` | The job, with its output so far. `?wait=<ms>`: when it has ended, or after that long |
| `DELETE …/jobs/:job` | Interrupts it, or takes it out of the queue. One that has ended is forgotten |

**A stream** has these lines, and empty ones to keep the connection alive:

```json
{"type":"started","id":"…"}
{"type":"output","output":{ … }}
{"type":"result","id":"…","status":"ok"}
```

**A job** has `id`, `status`, `code`, `output`, `created`, and later `started`, `ended`, `executionCount`, `error`, `userExpressions`, `truncated`.

- `status` is `queued`, `running`, `ok`, `error`, `aborted`, `cancelled`, `timeout`, or `failed` when the kernel ended.
- `output` is as in a notebook file, up to 16 MB.
- The 200 newest that have ended are kept, up to 64 MB of output.
- Nobody can answer `readline()` in a job.
- If you leave during `/execute`, the code goes on as a job.

### Asking a session

```bash
curl -H "Authorization: Bearer $TOKEN" "http://127.0.0.1:$PORT/sessions/$ID/table?name=cars&count=10"
```

| Request | Gives |
|---|---|
| `GET …/variables` | The variables. For Stata, the dataset |
| `GET …/table` | A page of a table: `?name=&start=&count=`. For Stata: `?start=&count=&variable=&formatted=true` |
| `GET …/history` | What was run, with its messages: the newest 200. At once |
| `GET …/loaded-packages` | R: `{"packages": […]}`, or `null` while code runs. At once |
| `POST …/r/:method` | R: a function of hera, such as `pkg_list` or `help_url`. The body has its arguments |
| `POST …/shiny` | R: starts the app in `appDir`, and answers `{"host", "port", "url"}`. Takes `host`, `port`, `env`, `launchBrowser`, `readyTimeout` too |

Except where it says "at once", they wait for cells that came before. `?timeout=` is in milliseconds from their turn. The answers are those of [`Session`](api/session.md).

Errors are `{"error", "name"}`:

| Status | |
|---|---|
| **400** | Something is missing or wrong in the request |
| **404** | No such session |
| **409** | The kernel has ended, or can't say this |
| **422** | The kernel's own error, or the app's |
| **503** | Themisto is stopping |
| **504** | It took too long |

### `GET /history`, `GET /history/:id`, `DELETE /history/:id`

With [`--history-dir`](guides/history.md#on-disk): the sessions on disk, the last used first; what one of them ran; and removing it. **409** while the session runs, **404** without the option.

### `GET /kernelspecs`

`{"kernelspecs": [{"name", "displayName", "language", "kernelType", "usable", "problem"}]}`: the names that `kernelName` takes.

### `GET /runtimes/:what`

What is installed on the computer. `:what` is `r`, `python`, `stata`, `ark` or `jupyter`.

```bash
curl -H "Authorization: Bearer $TOKEN" "http://127.0.0.1:$PORT/runtimes/python?minVersion=3.10"
themisto --find python --min-version=3.10        # the same, without a server
```

| For | Answer |
|---|---|
| `r`, `python`, `stata` | `{"kind", "installations", "chosen"}`, with [these fields](guides/environments.md#choosing-at-runtime). `chosen` is the one to use, or `null`. Its `meetsMinimum` says whether it is new enough |
| `ark` | `{"kind", "path"}` |
| `jupyter` | `{"kind", "kernels"}`: `name`, `displayName`, `language`, `argv`, `env`, `interruptMode`, `resourceDir`, `usable`, `problem` |

With `?home=<path>`, `chosen` is the one at that path, and there is no list.

### `POST /installs/:what`

Installs packages, as [Installing packages](guides/packages.md) describes.

| `:what` | Body |
|---|---|
| `r` | `rHome`, `libraries`, `name`, `minVersion`, `repos`, `update`, `optional`, `minRVersion`, `onDemandField`, `timeoutMs`, `whenInUse` |
| `python` | `venv`, `appDir`, `requirements`, `name`, `minVersion`, `index`, `update`, `timeoutMs`, `whenInUse` |
| `python-environment` | `python`, the interpreter to make it from, and `venv` |

The answer is a line of JSON for each thing that happens:

```json
{"type":"output","line":"…"}
{"type":"progress","phase":"…","done":3,"total":12}
{"type":"result", … }
```

An error ends it, as `{"type":"error","name","message"}`. Names to tell apart are `PackagesInUse`, with `sessions`; `RPackagesOffline`; and `PythonPackagesOffline`. Close the connection to give up an install that still waits.

`themisto --install python` and `--install python-environment` do the same without a server. The request goes to stdin, and the lines come on stdout. For `python`, give the environment's own interpreter as `python`, in place of `venv`.

### `/hosting/apps`

With `--apps`: the [Shiny apps](guides/hosting.md#if-an-app-fails). Visitors use `/apps/<name>/`.

### `GET /`

`{"api": 2, …}`: the version of this API. One without `api` is version 1, and has little of this.

### `POST /shutdown` — stop the supervisor

Stops every session, then Themisto. The answer comes first.

## 3. Themisto's WebSocket API

Connect to a session:

```text
ws://127.0.0.1:<wsPort>/sessions/<sessionId>/messages?token=<token>
```

You get `ready`. Send this:

```json
{"type":"execute","id":"1","code":"1 + 1","options":{}}
```

And this comes back, with more `message` frames around it:

```json
{"type":"message","channel":"iopub","msg_type":"execute_result","parent_msg_id":"1","content":{"data":{"text/plain":"[1] 2"}}}
{"type":"executed","id":"1","status":"ok","executionCount":1}
```

> [!IMPORTANT]
> **One WebSocket message may carry several frames**, one on each line. Split it at `\n`, and parse each line by itself.

### Client → Themisto

| `type` | With | Does |
|---|---|---|
| `execute` | `id`, `code`, `options` | Runs code in its turn. Ends with `executed` |
| `ask` | `id`, `what`, `args`, `timeout` | [Asks the session](#asking-a-session). `what` is `variables`, `table`, `loaded-packages`, `history`, `r` or `shiny`. Ends with `answer` |
| `request` | `id`, `channel`, `msgType`, `content`, `waitForCell` | Sends an allowed Jupyter request. The reply is a `message` |
| `inputReply` | `value` | Answers a question |

**Options of `execute`:** `timeout`, `interruptOnTimeout`, `allowStdin`, `stopOnError`, `userExpressions`, `silent`, `storeHistory`. They mean the same as [in JavaScript](api/types.md#executionoptions), but **`timeout` is 0**, none, unless you set it.

**`waitForCell: false`**: if completion or help would have to wait for a running R cell, you get an empty answer at once, with `metadata['jovian/busy']`.

#### Allowed requests

| Channel | `msgType` |
|---|---|
| shell | `complete_request`, `inspect_request`, `is_complete_request`, `kernel_info_request`, `history_request`, `comm_info_request`, `comm_open`, `comm_msg`, `comm_close` |
| control | `interrupt_request`, `debug_request` |

Anything else is refused. To run code, answer a question or stop the kernel, use what is made for that.

#### The queue

A session has one queue, for all its clients. The kernel gets one cell at a time.

- **A cell has ended** when its reply and all its output are there. Then `executed` comes.
- **`timeout`** counts from when the kernel starts on the cell. A question stops it for good. Then the kernel is interrupted.
- **`stopOnError`**: when the cell fails, those behind it end as `aborted`. A question about variables or a table is still answered.
- **When you leave**, what you sent still runs.
- **When the kernel ends or restarts**, the queue is emptied. `kernelExit` or `kernelRestarted` says so once, for all.

A Jupyter client's requests go straight to the kernel, which has a queue of its own.

### Themisto → client

| `type` | With | Means |
|---|---|---|
| `ready` | `replayed`, `dropped` | You are connected. The numbers are of messages kept for you |
| `message` | `channel`, `topic`, `msg_type`, `parent_msg_id`, `content` | The kernel sent this. `parent_msg_id` is the `id` it belongs to |
| `executed` | `id`, `status`, `executionCount`, `userExpressions`, `error` | Your cell has ended: `ok`, `error`, `aborted`, `timeout`, or `failed` when it could not be sent |
| `answer` | `id`, and `result` or `error` with `name` | The answer to your `ask` |
| `requestError` | `id`, `error` | Refused. Nothing else follows for this `id` |
| `kernelExit` | `reason` | The kernel died, or the session was stopped |
| `kernelRestarted` | | A new kernel took its place. What you waited for won't come |

A frame that makes no sense gets `requestError` if it has an `id`, and is ignored otherwise.

<details>
<summary>A completion, from start to end</summary>

```json
→ {"type":"request","id":"7f3…","channel":"shell","msgType":"complete_request","content":{"code":"pri","cursor_pos":3}}
← {"type":"message","channel":"iopub","topic":"kernel_core.<kernel>.status","msg_type":"status","parent_msg_id":"7f3…","content":{"execution_state":"busy"}}
← {"type":"message","channel":"shell","topic":"complete_reply","msg_type":"complete_reply","parent_msg_id":"7f3…","content":{"status":"ok","matches":["print"],"cursor_start":0,"cursor_end":3,"metadata":{}}}
← {"type":"message","channel":"iopub","topic":"kernel_core.<kernel>.status","msg_type":"status","parent_msg_id":"7f3…","content":{"execution_state":"idle"}}
```

</details>

### Several clients

Any number can be connected to a session:

- **Output** goes to all of them.
- **A reply or a question** goes to the one whose code it is. If that one has gone, to all.
- **While nobody is there**, up to 64 MB is kept for the next one, the oldest dropped first (`--replay-buffer-mb`).
- **A restart or stop** by one is told to the others.

A [Jupyter client](guides/jupyter-server.md) counts as one of them.

### When a connection closes

| Code | Why |
|---|---|
| **1000** | The session was stopped |
| **1008** | There is no such session |
| **1013** | The client is more than 512 MB behind (`--max-client-buffer-mb`) |
| **4401**, **4403** | The token is missing, or web pages are refused |

A client that takes nothing for 60 seconds is hung up on. Messages are not compressed.

## 4. Ordering guarantees (and their absence)

- On **one** channel, messages come in order. **Between channels** they may not: output can come after the `execute_reply`. So wait for `executed`: it always comes last.
- Requests wait for running code, except `interrupt_request`, `debug_request`, and what a kernel can answer meanwhile: completion, help and `is_complete` in Python, `is_complete` in Stata.
- The keys inside a large `content` may come in another order. Parse it, don't compare text.

## Kernel registration (JEP 66)

How a kernel that Themisto starts reports its ports. You need this only to write a kernel.

| | The kernel sends | It gets |
|---|---|---|
| **Adrastea's way** | A signature, and JSON with its ports and `kernel_id`: the `--registration-id` it was started with | A signed `ACK`, or `REJECTED <why>`. Then it ends |
| **[JEP 66](https://github.com/jupyter/enhancement-proposals/pull/66)**, as Ark does | A signed `handshake_request` | `handshake_reply` `{"status": "ok"}` |

For JEP 66, Themisto writes a file with `transport`, `signature_scheme`, `ip`, `key` and `registration_port`, and passes it as `--connection_file`.

A session is ready when the kernel has confirmed that Themisto hears its output (`iopub_welcome`, of JEP 65). One that doesn't confirm gets half a second.

A kernel installed for Jupyter is given its ports, and has 30 seconds to start.
