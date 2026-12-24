# Protocol reference

Two protocols matter in Jovian:

1. **Jupyter messaging over ZMQ** between Themisto and each kernel (`elara` / `carpo` / `callisto`) — the standard protocol, version **5.6** (what `kernel_info_reply.protocol_version` reports).
2. **Themisto's HTTP + WebSocket API** between the TypeScript client (`lib/`) and Themisto — Jovian's own, thin, JSON API. You normally never touch it directly (`Session` does), but it is stable enough to script against.

## 1. Jupyter messages the kernels support

Handlers are registered in `KernelCore` (`native/src/adrastea/core/kernel/kernel_core.cpp`) and are the same for every kernel; the language-specific part is delegated to the interpreter.

| Message | Channel | Reply | Notes |
|---|---|---|---|
| `execute_request` | shell | `execute_reply` | Fields honoured: `code`, `silent`, `store_history`, `allow_stdin`, `stop_on_error`, `user_expressions`. Output arrives on iopub while it runs. |
| `complete_request` | shell | `complete_reply` | `matches`, `cursor_start`, `cursor_end`. |
| `inspect_request` | shell | `inspect_reply` | `found`, `data` (mime bundle). `detail_level` is accepted but ignored by both kernels. |
| `is_complete_request` | shell | `is_complete_reply` | `status`: `complete` / `incomplete` / `invalid` (Carpo may answer `unknown` if its helper fails). |
| `kernel_info_request` | shell | `kernel_info_reply` | Adds `protocol_version`. |
| `history_request` | shell | `history_reply` | `hist_access_type` = `tail` (default) / `range` / `search`; see [History](guides/history.md). |
| `comm_info_request` | shell | `comm_info_reply` | Optional `target_name` filter. |
| `comm_open` / `comm_msg` / `comm_close` | shell (client → kernel); iopub (kernel → client) | — | See [Comms](guides/comms.md). |
| `interrupt_request` | control | `interrupt_reply` | Serviced **while code runs** (see [Architecture](architecture/overview.md#inside-a-kernel-process-elara--carpo)). |
| `shutdown_request` | control | `shutdown_reply` | Content `{restart}`; the reply echoes it. The kernel also publishes an iopub `shutdown` message. |
| `input_request` (kernel → client) / `input_reply` | stdin | — | Only sent when the `execute_request` had `allow_stdin: true`. |

iopub messages the kernels publish: `status` (`busy` / `idle` around **every** request the kernel handles, not just executes; `starting` once at start-up), `execute_input`, `stream` (`stdout` / `stderr`), `display_data`, `update_display_data`, `clear_output`, `execute_result`, `error`, `comm_open` / `comm_msg` / `comm_close`, `shutdown`, `interrupt`, and an `iopub_welcome`.

**`stream` messages are coalesced.** A `print()` in a loop is one or two writes per line, and publishing each write on its own would flood ZMQ, the relay and the client far faster than they drain. The interpreter base class (`adrastea::Interpreter::publishStream`) therefore buffers stdout/stderr text and publishes it as **one `stream` message at most every ~50 ms, or as soon as 16 KB have accumulated** (the first write after a quiet period goes out at once). A different stream (stdout → stderr) starts a new message. Ordering is preserved: the buffer is flushed before any other output (`execute_result`, `display_data`, `update_display_data`, `error`, `clear_output`), before an `input_request` (so a prompt printed just before it comes first), and before the `execute_reply`; a small flusher thread flushes stale text while the interpreter is busy computing without writing. Chunk boundaries are therefore up to the kernel: a token such as `tick 3` may be split across two messages, so match on accumulated text.

What the coalescing buys, measured with Elara on Windows (a flood of 20 000 `cat()` lines; a line every 100 ms):

| Setting | Flood | Messages | Delay of a trickled line (median / max) |
|---|---|---|---|
| none (every write its own message) | 50 000 lines: 17.7 s | ~5 per line | -- |
| 10 ms / 4 KB | 167 ms | 59 | 10 / 20 ms |
| **50 ms / 16 KB (default)** | **166 ms** | **15** | **12 / 19 ms** |
| 250 ms / 256 KB | 176 ms | 1 | 144 / 266 ms |

Without it, R's several writes per line become several messages each, about 70x slower on a flood; beyond the default, bigger batches save nothing measurable and make live output lag. Both limits can be changed for such measurements through `JOVIAN_STREAM_FLUSH_MS` and `JOVIAN_STREAM_FLUSH_BYTES` in the environment the kernel starts in. Other message types (`display_data`, `update_display_data`, ...) are not coalesced.

### `execute_request` details

- `stop_on_error: true` — if this request fails, requests already queued behind it on the kernel's shell socket get a reply with `status: "aborted"` instead of running. (Themisto sends one cell at a time, so it also aborts those that wait in [its queue](#the-queue).)
- `user_expressions` — `{name: "expression"}`, evaluated **after** the code and **only if it succeeded**; the reply's `user_expressions` holds `{name: {status: "ok", data: {"text/plain": …}, metadata: {}}}` or `{name: {status: "error", ename, evalue, traceback: []}}` per expression. R evaluates in the global environment via `print()` capture; Python via `eval()` + `repr()`.
- `silent: true` — no `execute_input`, no execution-count increment, no history entry.
- Kernel replies use `status`: `ok`, `error` (with `ename`, `evalue`, `traceback`), or `aborted`.

### How each kernel implements the language-specific requests

| Request | Elara (R) | Carpo (Python) | Callisto (Stata) |
|---|---|---|---|
| execute | `.jv.call("execute", …)` — each top-level expression evaluated with base R | `__carpo_run(code, globals)` in the bootstrap module (`ast` split; last expression auto-displayed) | the cell as a temporary do-file, `include`d; Stata's output buffer streamed; graphs exported as PNG |
| complete | `hera` → `utils:::.completeToken` | `rlcompleter` | Mata: variable names, global and local macros |
| inspect | `hera` — class, printed form and help (HTML + text) | `inspect.signature`, `Type:`, docstring or `repr` (text/plain only) | `describe` + `summarize` of a variable (text/plain) |
| is_complete | `R_ParseVector` status | `codeop.compile_command` | open `{`, `/*` or trailing `///` |
| `kernel_info` | `implementation: "xr"`, `language_info.name: "R"`, version = R's | `implementation: "carpo"`, `language_info.name: "python"`, version = Python's, `banner: "carpo (Python x.y.z)"` | `implementation: "callisto"`, `language_info.name: "stata"`, version = `c(stata_version)`, `banner: "callisto (Stata x.y ED)"` |
| interrupt | sets `R_interrupts_pending` / `UserBreak` | real SIGINT → `KeyboardInterrupt` | `StataSO_SetBreak()` → `r(1)` |
| comms | full: `.elara.CommManager`, `Comm` | none — nothing in the bootstrap registers comm targets, so every `comm_open` is answered with a `comm_close` and `comm_info` is empty | none, as for Carpo |

## 2. Themisto's HTTP API

Base URL `http://127.0.0.1:<httpPort>`; both ports, the access token and Themisto's process id are announced on its stdout at start-up as one JSON line:

```json
{"type":"supervisorReady","httpPort":51662,"wsPort":58722,"token":"<64 hex digits>","pid":4242}
```

This section describes the default, for one program on the same machine. Opened to others ([Themisto as a server](guides/server.md)), both ports are the same one, the line also has a `url`, paths start with `--base-url`, and other ways to get in are added.

Bodies are JSON. Errors are `{"error": "<message>"}`.

### Access

The API runs code and loads shared libraries from paths it is given, and 127.0.0.1 keeps other machines out but not other programs on this one. So (`native/src/themisto/access.hpp`):

- **Every request needs the token** from the ready line: `Authorization: Bearer <token>` (or Jupyter's `token <token>`) on HTTP; on the WebSocket, `?token=<token>` in the URL (Node's WebSocket cannot send headers) or the same header. Without it: **401** `{"error":"missing or wrong access token"}`, and a WebSocket is closed with code **4401**.
- **Nothing from a web browser is accepted** (unless `--allow-origin` names the page, or it is Themisto's own with `--jupyter`, `--root-dir` or a login), token or not: a request with an `Origin` header, which browsers always send and Node never does, gets **403** (WebSocket: close code **4403**). This stops a web page the user visits from reaching the API.
- The token is random per start, or the parent's choice through `JOVIAN_SUPERVISOR_TOKEN` in Themisto's environment (not its command line, which other users can read). `--no-auth` turns the check off; it exists for tests only.

Command-line options: `--kernel-exe`, `--python-kernel-exe`, `--stata-kernel-exe`, `--registration-ip`, `--idle-shutdown-minutes N` (exit, stopping every session, after N minutes with no WebSocket client connected, no request and no kernel at work), `--end-with-stdin` (exit, stopping every session, when standard input ends: give Themisto a pipe that you keep open, and it ends with your program, even if that is killed), `--no-busy-helper` (see `busyHelper` below), `--replay-buffer-mb`, `--max-client-buffer-mb`, `--max-memory-mb`, `--max-running-seconds`, `--max-sessions`, `--history-dir`, `--history-days`, `--warm-kernels`, `--no-auth`, and those of [the server guide](guides/server.md). None of Jovian's kernels has to be there: a missing one only fails the sessions that ask for it.

### `POST /sessions` — create

Request body (every field optional; unset means "empty"):

| Field | Type | Meaning |
|---|---|---|
| `kernelType` | `"r"` \| `"python"` \| `"stata"` \| `"ark"` | Default `"r"`. A type with no kernel executable available fails just this call. |
| `rHome`, `rPath`, `rLibs` | string | R installation (`R_HOME`), directory containing `R.dll` (Windows), extra library path (`R_LIBS`). |
| `pandocPath` | string | Directory of a pandoc binary (`RSTUDIO_PANDOC`, added to `PATH`). |
| `pythonHome`, `pythonPath`, `venvPath` | string | Python prefix (`PYTHONHOME`), extra `PYTHONPATH`, venv whose `site-packages` is added to `sys.path`. |
| `stataHome`, `stataEdition` | string | Stata directory and edition (`"mp"`, `"se"`, `"be"`). |
| `arkPath` | string | For `"ark"`: the ark executable (Posit's R kernel, not shipped with Jovian). R comes from `rHome` (`R_HOME`). |
| `kernelName` | string | A kernel by name, in place of all the fields above: an installed Jupyter kernel's folder name (`python3`, `ir`), or `jovian-r`, `jovian-python`, `jovian-stata`. See `GET /kernelspecs`. |
| `workingDirectory` | string | Directory the kernel process starts in. Must exist. |
| `queueSize` | number | How many cells may wait to run (default 100); one more is refused. |
| `limits` | object | `{"memoryMb", "runningSeconds"}`: what the session may use, at most the supervisor's own [limits](guides/server.md#limits). |
| `busyHelper` | boolean | Default `true`: while this R session runs a cell, a second R process answers `complete_request` and `inspect_request` ([Kernels](kernels.md#completion-inspection-is_complete)). |

A session waits to start while an install replaces packages in its library or environment (see [`POST /installs/:what`](#post-installswhat)).

`rHome`, `pythonHome`, `stataHome` and `arkPath` are found when left out: `$R_HOME`, `$PYTHONHOME`, `$STATA_HOME` or `$ARK_PATH`, else as `GET /runtimes/:what` finds them. What was found is remembered.

Responses:

- **200** — the session object: `{"sessionId", "status", "kernelType", "workingDirectory", "pid", "memoryBytes", "heartbeat", "executionState", "connections", "options"}` (`options`: every create field it was started with, so a client reconnecting later can rebuild it). `status` is `starting` \| `ready` \| `stopped` \| `crashed`; `executionState` is what the kernel last said (`starting` \| `idle` \| `busy` \| …) and `connections` how many clients are attached; `memoryBytes` is `null` when unavailable; `heartbeat` is `{"hasPong", "rttMs", "sinceLastPongMs", "misses"}` (see below) or `null` when the session has no client.
- **400** — `{"error": …}`: the body is not JSON, or a field has the wrong type.
- **429** — the user has as many sessions as `--max-sessions` allows.
- **500** — `{"error": …}`: no kernel executable for that `kernelType`; `workingDirectory does not exist or is not a directory: <path>`; the kernel failed to register (R not found, …), or an installed one ended while it started, three times.

### `GET /sessions` and `GET /sessions/:id`

`{"sessions":[<session object>, …]}` and `<session object>`; **404** `{"error":"session not found"}` for an unknown id. `Session.status()` is a `GET /sessions/:id`.

The session object's `heartbeat` reports the supervisor's ping to the kernel's heartbeat channel: `hasPong` (false until the first ping is answered), `rttMs` (round trip of the last answered ping), `sinceLastPongMs` (age of that answer) and `misses` (consecutive unanswered pings; `0` is healthy). The kernel answers from a thread separate from the one running code, so it stays fresh while a cell runs; it is a liveness signal, not a "kernel is free" signal.

### `GET /kernelspecs`

`{"kernelspecs":[{"name", "displayName", "language", "kernelType", "usable", "problem"}, …]}`: what `kernelName` can be. The `kernel.json` files are read at each request, from the folders Jupyter looks in. `problem` says why one that is not `usable` is not (its program is missing, say).

### `GET /runtimes/:what`

What is installed on the supervisor's machine, searched for at each request. `themisto --find <what> [--home=PATH] [--min-version=X]` prints the same without starting a supervisor.

- **`r`, `python`, `stata`** — `{"kind", "installations":[{"home", "label", "source", "usable", "version"?, "problem"?, "executable"?, "editions"?, "licensed"?}, …], "chosen"}`. `chosen` is the installation to use, with `meetsMinimum`: the first that is usable and at least `?minVersion=`, else the first; `null` when there is none. With `?home=` it is the one at that path, or `null`, and `installations` is left out. The fields are described in [Environments](guides/environments.md#choosing-at-runtime).
- **`ark`** — `{"kind", "path"}`, `path` being `null` when there is none.
- **`jupyter`** — `{"kind", "kernels":[{"name", "displayName", "language", "argv", "env", "interruptMode", "resourceDir", "usable", "problem"?}, …]}`.
- **404** for anything else.

### `GET /`

`{"api": 2, …}`: the version of this API. A supervisor that gives none has version 1, without what follows here.

### `GET /sessions/:id/variables`, `/table`, `/loaded-packages`, `/history` and `POST /sessions/:id/r/:method`, `/shiny`

What a session can be asked. The kernel is asked in turn, behind the cells that wait to run; `?timeout=` is in ms, counted from its turn, and an answer that takes longer is interrupted. The same can be asked over the WebSocket, with an `ask` frame.

- **`/variables`** — R and Python: the variables; Stata: the dataset in memory.
- **`/table`** — R and Python: `?name=&start=&count=`, a page of a data frame's rows. Stata: `?start=&count=&variable=&formatted=true`, a page of the data (`variable` as often as needed).
- **`/loaded-packages`** — R: `{"packages": […]}`, or `null` while a cell runs or waits, when it can't be told. Answered at once.
- **`/history`** — any kernel: what clients ran, `[{"id", "code", "executionCount", "time", "messages", "truncated"?}, …]`, oldest first; `messages` are the `message` frames each produced. The newest 200, with up to 500 000 bytes of stream messages each (`truncated`: older ones were dropped). It is kept over a restart. Answered at once.
- **`/r/:method`** — R: one of hera's functions (`pkg_list`, `help_url`, … in `packages/hera/R`), its arguments the body.
- **`/shiny`** — R: starts the app in `appDir` (body: `appDir`, `host`?, `port`?, `env`?, `launchBrowser`?, `readyTimeout`?, default 10 000 ms) and answers `{"host", "port", "url"}` once it takes connections. Without `port` a free one is found, and another tried when it was taken in between. The app has the session to itself until it is interrupted.

The answers are those of `listVariables()`, `readTable()`, `session.stata` and `session.r` ([Session](api/session.md)). Errors are `{"error", "name"}`: **400** something is missing or wrong in the request, **404** no such session, **409** the kernel has ended or is not one that can say, **422** the kernel's own error, or the app's, **503** the supervisor is stopping, **504** it took too long.

`/variables` is remembered until something runs, unless code of the session's may still change them by itself (a thread, a timer).

### `POST /sessions/:id/execute` and `/jobs`

Code run with HTTP alone, in the same queue as everything else. The body is `code` with the options of an `execute` frame (`timeout`, `stopOnError`, `userExpressions`, …) and, if you like, an `id` of your own (**409** when it is taken).

- **`POST …/execute`** answers when the code has ended, with the job (below). With `"stream": true` the answer is one JSON object a line, as it happens: `{"type":"started","id"}`, `{"type":"output","output"}` for each output, and last `{"type":"result", …}`, the job without its output. Empty lines keep the connection alive. A client that leaves leaves the code running, as a job.
- **`POST …/jobs`** answers at once, **202**, with the job.
- **`GET …/jobs`** — `{"jobs": […]}`, the oldest first, without code and output.
- **`GET …/jobs/:job`** — the job, with its output so far. `?wait=<ms>`: answered when it has ended, or after that long.
- **`DELETE …/jobs/:job`** — `{"id", "cancelled"}`. One that waits never runs; one that runs is interrupted (`cancelled: true`); one that has ended is forgotten (`false`).

A job is `{"id", "status", "created", "started"?, "ended"?, "code", "output", "executionCount"?, "error"?, "userExpressions"?, "truncated"?}`. `status` is `queued` \| `running` \| `ok` \| `error` \| `aborted` \| `cancelled` \| `timeout` \| `failed` (the kernel ended or was restarted). `output` has what a notebook file would (nbformat 4: `stream`, `execute_result`, `display_data`, `error`; `clear_output` and `update_display_data` are applied), up to 16 MB of it. The session keeps its 200 newest jobs that have ended, up to 64 MB of output. Nobody can answer `readline()` in a job: it fails, or gets an empty answer, as the kernel does without `allowStdin`.

### `GET /history`, `GET /history/:id`, `DELETE /history/:id`

With `--history-dir`: the sessions whose history is on disk, `{"sessions":[{"sessionId", "running", "created", "lastUsed", "kernelType", "kernelName", "workingDirectory"}, …]}`, the last used first; what one of them ran, as `GET /sessions/:id/history` has it; and removing it (**409** while the session runs). **404** without the option.

### `GET|PUT|DELETE /hosting/apps/:name`, `POST /hosting/apps/:name/restart`

With `--apps`: the [Shiny apps](guides/hosting.md#looking-after-them) that are served. Visitors use `/apps/<name>/`.

### `POST /installs/:what`

Installs packages, as [Environments](guides/environments.md#installing-r-packages) describes; the request says what:

| `:what` | Body |
|---|---|
| `r` | `rHome`, `libraries` (installed into the first), `name`, `minVersion`, `repos`, `update`, `optional`, `minRVersion`, `onDemandField`, `timeoutMs`, `whenInUse` |
| `python` | `venv`, `appDir`, `requirements`, `name`, `minVersion`, `index`, `update`, `timeoutMs`, `whenInUse` |
| `python-environment` | `python` (the interpreter to make it from), `venv` |

The answer is one JSON object a line, as it happens: `{"type":"output","line"}`, `{"type":"progress","phase","done"?,"total"?,"current"?,"bytes"?}` and last `{"type":"result", …}` or `{"type":"error","name","message","sessions"?}`. Empty lines keep the connection alive. Closing the connection gives up an install that is still waiting. Names of errors to tell apart: `PackagesInUse` (`sessions`: which), `RPackagesOffline`, `PythonPackagesOffline`.

`themisto --install python` and `themisto --install python-environment` do the same without a supervisor (and so without waiting for its sessions): the request on stdin, the same lines on stdout, exit code 1 for an error. For `python`, the field `python` is there the environment's own interpreter, in place of `venv`.

### `DELETE /sessions/:id` — stop

Sends the kernel a `shutdown_request` with `restart: false`, waits up to ~2 s for a clean exit, then force-kills, and removes the session. **200** `{"sessionId","status":"stopped"}`; **404** if unknown. A stopped session id is gone for good.

### `POST /sessions/:id/restart` — restart

Optional body, same shape as create. **Without a body** (or with `{}`) the session's original options are reused; **with one** it replaces them *wholesale* — unset fields become empty, they are *not* merged with the old values. (`Session.restart(options)` in `lib/` does the merge for you before sending.) The old kernel gets `shutdown_request{restart:true}`; a new kernel starts under the **same session id**; meanwhile the session stays listed, as `starting`, and its clients stay connected. **200** the session object, as for create; **500** `{"error"}`.

### `POST /shutdown` — stop the supervisor

Stops every session (as `DELETE` would) and then Themisto itself. **200** `{"status":"shutting down"}`, sent before the stopping. `SessionManager.stopAll()` uses it.

### Kernel registration (JEP 66)

A session is reported ready once the kernel has confirmed the supervisor's subscription to its output (the `iopub_welcome` of JEP 65), so nothing the first cell prints can be published before the supervisor listens; a kernel that sends none (not every Jupyter kernel does) is given half a second. Before that, an installed kernel has up to 30 seconds to start listening. A kernel Themisto starts binds its own ports and reports them on the registration socket (the ports it is bound to, never ones chosen beforehand). Two forms are accepted: Adrastea's own (a signature frame and a JSON object with `kernel_id` -- the `--registration-id` the kernel was started with -- and the ports as strings, answered with a signed `ACK`; one whose signature does not check, or whose `kernel_id` is not the launch being waited for, is answered with a signed `REJECTED <why>` and the kernel ends), and the standard Jupyter handshake of [JEP 66](https://github.com/jupyter/enhancement-proposals/pull/66) that other kernels, such as Posit's Ark, use: a complete signed `handshake_request` message from a REQ socket, answered with a signed `handshake_reply` `{"status":"ok"}`. For those Themisto writes a registration file (`transport`, `signature_scheme`, `ip`, `key`, `registration_port`) and passes it as `--connection_file`.

## 3. Themisto's WebSocket API

Connect to `ws://127.0.0.1:<wsPort>/sessions/<sessionId>/messages?token=<token>` (see [Access](#access)). An unknown session id closes the socket with code **1008** (`unknown session`). All frames are JSON text, sent uncompressed (the server does not accept `permessage-deflate`: the client is on the same machine, and compressing a large message cost several times what sending it does).

**One WebSocket message may carry several frames**, separated by `
` (each frame is a single line of JSON; JSON text never contains a raw newline): split every message on `
`. Each connection has its own sender thread and queue (`native/src/themisto/outbox.hpp`); what has queued up while the previous send went out is sent together, up to 1 MB per message, and the sender waits while more than 1 MB is still unsent. This keeps a kernel that outpaces the client (tens of thousands of messages a second) from stopping the connection from reading the client's requests. Nothing is dropped on the way to a client that is connected: the IOPub sockets have no high-water mark. A client more than 512 MB behind (`--max-client-buffer-mb`) is disconnected with code **1013**. When Themisto closes a connection, a client that does not answer the Close within 5 seconds is hung up on; so is one that takes nothing for 60.

### Several clients

Any number of clients can be connected to a session:

- **Output** (iopub) goes to all of them, whoever ran the code.
- **A reply**, and an `input_request`, goes to the one whose request it belongs to; when that one is gone, to all that are there (one may be the same user, reconnected).
- **While none is connected**, what the kernel sends is kept, up to 64 MB (`--replay-buffer-mb`), the oldest dropped first. The next client gets it right after its `ready` frame, which says how many messages were `replayed` and how many `dropped`. What came before the first client ever connected is not kept.
- **A restart or stop** by one of them is told to the others (`kernelRestarted`, `kernelExit`).

A Jupyter client on `/api/kernels/<id>/channels` ([server mode](guides/server.md#the-jupyter-server-api)) counts as one of them, in Jupyter's own format.

### Client → Themisto

| Frame | Fields | Effect |
|---|---|---|
| `execute` | `id`, `code`, `options` (`silent`, `storeHistory`, `allowStdin`, `stopOnError`, `userExpressions`, `timeout`, `interruptOnTimeout`) | Queues the code; at its turn it goes to the kernel as an `execute_request` with `msg_id = id`. Its end is an `executed` frame. See [The queue](#the-queue). |
| `ask` | `id`, `what`, `args`, `timeout` | Asks what the HTTP routes above answer: `what` is `variables`, `table`, `loaded-packages`, `history`, `r` (`args`: `method`, `args`) or `shiny`; `args` are the route's query or body. Answered by an `answer` frame. |
| `inputReply` | `value` | Sends `input_reply` on the stdin channel — the only thing that unblocks a pending `input()` / `readline()`. |
| `request` | `id`, `channel` (`"shell"` \| `"control"`), `msgType`, `content`, `waitForCell` | Sends any **whitelisted** request with `msg_id = id`. A `complete_request` or `inspect_request` for an R session that is running a cell is answered by its helper; what the helper doesn't know waits for the cell, or with `waitForCell: false` is answered at once, empty, with `metadata['jovian/busy']`. |

#### The queue

A session has one queue for all its clients, and Themisto sends the kernel one cell at a time. (A Jupyter client's requests go straight to the kernel, which has a queue of its own.) An `ask` that needs the kernel takes its place in the same queue.

- A cell has **ended** when both its `execute_reply` and its `status: idle` have come, so when all its output has. Then the client that sent it gets `executed`.
- **`timeout`** (ms; default 0, none) counts from when the kernel starts on the cell, not from when it was sent, and stops for good at an `input_request`. When it fires, the kernel is interrupted, and the next cell waits until the interrupt was answered (at most 5 s), so that it isn't the one interrupted. With `interruptOnTimeout: false` the kernel is left alone, and the next cell waits in the kernel's own queue.
- **`stopOnError`**: when the cell fails, the cells behind it end as `aborted`, without being run.
- What a client sent runs also when the client has gone.
- When the kernel ends or is restarted, the queue is emptied without an `executed` for each: `kernelExit` or `kernelRestarted` says it for all.

#### Allowed requests

`request` whitelist — anything else is refused:

| Channel | Allowed `msgType` |
|---|---|
| shell | `complete_request`, `inspect_request`, `is_complete_request`, `kernel_info_request`, `history_request`, `comm_info_request`, `comm_open`, `comm_msg`, `comm_close` |
| control | `interrupt_request` |

`execute_request` (own frame: it owns stdin/history semantics), `input_reply` (own frame) and `shutdown_request` (a lifecycle operation — a raw one would kill the kernel behind the supervisor's back; use `DELETE` / `restart`) are deliberately excluded. A frame that is not JSON, or has no `id`, is ignored when it is malformed; one with an `id` is answered with `requestError`.

### Themisto → client

| Frame | Fields | Meaning |
|---|---|---|
| `ready` | `replayed`, `dropped` (only when not both zero) | Sent right after the connection opens and the session is bound. See [Several clients](#several-clients). |
| `message` | `channel`, `topic`, `msg_type`, `parent_msg_id`, `content` | Every kernel message on iopub, shell, control or stdin. `channel` is `"iopub"` \| `"shell"` \| `"control"` \| `"stdin"`. `parent_msg_id` is the `id` of the frame that caused it, which is how replies are correlated. |
| `executed` | `id`, `status`, `executionCount`?, `userExpressions`?, `error`? | An `execute` has ended, after everything it printed: `ok`, `error` (the code failed), `aborted`, `timeout`, or `failed` (it could not be sent to the kernel). `error` says why. Also the end of a Shiny app, with the id of the `ask` that started it. It goes to the client that sent it; when that one is gone, as a reply does. |
| `answer` | `id`, `result` or `error` and `name` | The answer to an `ask`: what the HTTP route answers, or its error. |
| `kernelExit` | `reason` | The kernel process died unexpectedly (`kernel process exited unexpectedly (process exited with code 0x…)`) or its heartbeat gave up. Also sent when a client, or `DELETE`, stopped the session (`the session was stopped`); the connection is then closed with code 1000. |
| `kernelRestarted` | — | The session was restarted: a new kernel has taken the place of the old one, whose requests get no reply. The connection goes on. |
| `requestError` | `id`, `error` | An `execute` or `request` frame was refused: `session not found`, `Execution queue is full`, `'<type>' is not an allowed request on the '<channel>' channel`, or `invalid <type> frame: …` (a field of the wrong type). No reply, and no `executed`, will follow. |
| `log` | `level`, `message`, `data` | Handled by the TypeScript client (replayed through its logger); the native supervisor does not currently emit it. |

Example — `complete_request` round trip:

```json
→ {"type":"request","id":"7f3…","channel":"shell","msgType":"complete_request","content":{"code":"pri","cursor_pos":3}}
← {"type":"message","channel":"iopub","topic":"kernel_core.<kernel>.status","msg_type":"status","parent_msg_id":"7f3…","content":{"execution_state":"busy"}}
← {"type":"message","channel":"shell","topic":"complete_reply","msg_type":"complete_reply","parent_msg_id":"7f3…","content":{"status":"ok","matches":["print"],"cursor_start":0,"cursor_end":3,"metadata":{}}}
← {"type":"message","channel":"iopub","topic":"kernel_core.<kernel>.status","msg_type":"status","parent_msg_id":"7f3…","content":{"execution_state":"idle"}}
```

`content` is the kernel's own. For a message whose content is 64 KB or more, the supervisor puts the JSON text the kernel sent into the frame as it is, without parsing it and writing it again (which was two thirds of what a large output or reply cost): the keys of such a frame come in a different order, and the content keeps the kernel's spelling of it (its escapes, its key order). The supervisor has checked the signature, and that the text is one line of valid UTF-8; text that is not (JSON over several lines, bytes that are not UTF-8) is parsed and written again, as every smaller message is. A client parses each line of a frame on its own and skips one that does not parse.

## 4. Ordering guarantees (and their absence)

- Messages on **one** ZMQ channel arrive in order. Across channels there is **no** ordering guarantee: iopub output published before an `execute_reply` can be relayed *after* it. The `executed` frame is sent when both the reply and the `idle` that ends the output have come, so a client that waits for it has everything.
- Requests are answered by the kernel's main thread, so they queue behind a running execution -- except `interrupt_request` and the requests a kernel answers while busy (Carpo: `complete_request`, `inspect_request`, `is_complete_request`; Callisto: `is_complete_request`), which get their reply during it. Each still gets its own `status` busy/idle pair, parented to it.
