# Jovian Architecture Overview

Read this before you change how Jovian works inside. After it you know which program does what, on which thread, and where to look in the code.

```mermaid
flowchart TB
    app["<b>Your application</b><br/>SessionManager, Session"]
    themisto["<b>Themisto</b><br/>queue, history and clients of each session"]
    elara["<b>Elara</b><br/>R"]
    carpo["<b>Carpo</b><br/>Python"]
    callisto["<b>Callisto</b><br/>Stata"]
    app <-->|"HTTP, and a WebSocket for each session"| themisto
    themisto <-->|"ZeroMQ"| elara
    themisto <-->|"ZeroMQ"| carpo
    themisto <-->|"ZeroMQ"| callisto
```

**Every session is a process of its own.** So a crash in R can't take your application down, and a session in a long call holds up no other. Your application needs no native module either: only Themisto speaks ZeroMQ.

## Components

The parts are named after moons of Jupiter:

| Name | Is | In |
|---|---|---|
| **Jovian** | The whole, and the TypeScript library | `lib/` |
| **Themisto** | The supervisor: starts and watches the kernels | `native/src/themisto` |
| **Elara** | The R kernel. Its R code is `hera` | `native/src/elara`, `packages/hera` |
| **Carpo** | The Python kernel | `native/src/carpo` |
| **Callisto** | The Stata kernel | `native/src/callisto` |
| **Adrastea** | What the kernels and Themisto share: messages, sockets, the loop that takes requests. A static library | `native/src/adrastea`, `native/include/adrastea` |

## Follow a cell

What happens at `session.execute('1 + 1')`:

```mermaid
sequenceDiagram
    participant S as Session
    participant T as Themisto
    participant K as Kernel
    S->>T: execute { id, code, options }
    Note over T: waits for its turn in the CellQueue
    T->>K: execute_request
    K-->>T: status busy, execute_input
    K-->>T: stream, display_data, execute_result, error
    T-->>S: message, for each of them
    K-->>T: execute_reply, status idle
    T-->>S: executed { id, status }
    Note over S: execute() resolves
```

| Step | In the code |
|---|---|
| The queue | `CellQueue`, in Themisto. It sends the next cell after both the reply and `idle` |
| Taking the request | `KernelCore::executeRequest`, on the kernel's main thread |
| Running it | `.jv.call("execute", …)` in R, `__carpo_run()` in Python |
| Events and the result | `MessageRouter` and `Session`, in `lib/` |

## Starting a session

`POST /sessions` starts the kernel's program. Then the two find each other:

1. Themisto gives the kernel an address to report to, a key, and an id for this launch.
2. The kernel opens five ports of its own, and reports them, signed with the key.
3. Themisto checks the signature and the id, and connects.

A kernel never lets go of a port once it has it, so no other program can take one in between. A report with a wrong signature or an old id is refused, so nothing else can pose as a kernel.

Themisto waits up to 60 seconds, or until the process ends. The key signs every message after that (`hmac-sha256`). All of it stays on 127.0.0.1, unless you [open Themisto to others](../guides/server.md).

On Windows, the kernels end with Themisto, however it ends: they are in one job object.

## Channels and threads

### Jupyter channels

A kernel has five sockets, as every Jupyter kernel:

| Channel | Carries |
|---|---|
| shell | Code to run, completion, help, history, comms, and the answers |
| control | Interrupt and shutdown |
| stdin | The kernel's questions, and your answers |
| iopub | All output, and `status` |
| heartbeat | Pings |

<details>
<summary>The kinds of ZeroMQ socket</summary>

In the kernel, all are ROUTER sockets except iopub. That is an XPUB, owned by the publisher thread, which gets its messages over a PUB inside the process.

In Themisto, shell, control and stdin are DEALERs, iopub is a SUB, and the heartbeat a REQ. The three DEALERs have one routing id: a kernel sends its questions to the id that sent the code.

</details>

### Inside a kernel process (Elara / Carpo)

| Thread | Does |
|---|---|
| **Main** | Takes requests **and** runs the language. When nothing is asked, it calls `Interpreter::idle()` about every 20 ms |
| **Control watcher** | Listens for an interrupt while code runs |
| **Busy requests** | Answers what can be answered while code runs (`Interpreter::answersWhileBusy()`) |
| **Publisher** | Sends the output |
| **Heartbeat** | Answers pings, so also while code runs |
| **Stream flusher** | Sends printed text that is still held back |

R and Python insist on the main thread. So while code runs, nobody would read the sockets, and an interrupt would come too late. **That is what the control watcher is for:**

- It is on only between `Server::beginExecution()` and `endExecution()`. An interrupt outside of these does nothing, so it can't hit the next cell.
- It looks at the control socket every 5 ms, and passes an interrupt on at once: `R_interrupts_pending` or `UserBreak` for R, a real SIGINT for Python.
- It reads the shell socket too. What can be answered now goes to the busy-requests thread. The rest waits, in order.

`interruptRequestImpl()` is therefore called from another thread. [C++ usage](../cpp-usage.md#threads) says what is allowed there.

**Locks:** one for the control and shell sockets, another for what goes out on iopub.

### Inside Themisto

| Thread | Does |
|---|---|
| HTTP server | Creates, lists, stops and restarts sessions |
| WebSocket server | One connection for each client of a session |
| **Poll, one for each session** | Every 5 ms: is the process alive? Takes what the kernel sent, and passes it on |
| Output and heartbeat, for each session | Take in output, and send pings |
| Pump, one for each kernel | Prints what the kernel writes to stdout and stderr, after `[elara]` or the like |

- Each session has a lock. A request in the middle of a restart waits, and reaches the new kernel.
- `DealerChannel` lets one thread at a time use a socket.

### Crash detection

| | Notices | After |
|---|---|---|
| **The process** | A kernel that died | A few milliseconds |
| **The heartbeat** | A kernel that lives but is stuck | 60 to 80 seconds: three pings of 20 seconds |

What the dead kernel still sent is passed on first. Then clients get `kernelExit`, with the exit code in words where it is known. A stop or restart that you asked for is not a crash: a flag is set first.

## Follow the other messages

### Request / reply (`complete`, `inspect`, `is_complete`, `kernel_info`, `history`, `comm_info`)

```mermaid
sequenceDiagram
    participant S as Session
    participant T as Themisto
    participant K as Kernel
    S->>T: request { id, channel: shell, msgType: complete_request }
    alt it is on the list of allowed requests
        T->>K: complete_request
        K-->>T: complete_reply
        T-->>S: message, parent_msg_id = id
        Note over S: resolves, or rejects on error and aborted
    else it is not
        T-->>S: requestError { id, error }
    end
```

### Interactive input

```mermaid
sequenceDiagram
    participant A as Your code
    participant S as Session
    participant T as Themisto
    participant K as Kernel
    Note over K: readline() or input() waits
    K-->>T: input_request, on stdin
    T-->>S: message
    S-->>A: 'input_request' event
    Note over T: the execution's timeout stops
    A->>S: sendInputReply(value)
    S->>T: inputReply
    T->>K: input_reply
    Note over K: the code goes on
```

In the kernel, this is `adrastea::blockingInputRequest()`.

### Interrupt

```mermaid
sequenceDiagram
    participant S as Session
    participant T as Themisto
    participant W as Kernel: watcher
    participant M as Kernel: main thread
    Note over M: code runs
    S->>T: interrupt_request, on control
    T->>W: interrupt_request
    W->>M: R's flag, or SIGINT
    W-->>T: interrupt_reply
    T-->>S: interrupt() resolves true
    Note over M: the code ends with an error
    M-->>T: execute_reply
```

### Stop and restart

```mermaid
sequenceDiagram
    participant S as Session
    participant T as Themisto
    participant K as Kernel
    S->>T: DELETE /sessions/:id, or POST …/restart
    Note over T: from here, an exit is not a crash
    T->>K: shutdown_request { restart }
    K-->>T: shutdown_reply
    T-->>S: 'shutdown_reply' event
    Note over T,K: 2 s without an answer, 12 s with one, then by force
    alt stop()
        Note over T: the session is removed
        Note over S: 'stopped'
    else restart()
        T->>K: a new kernel, same session id
        Note over S: 'restarted'
    end
```

## Dynamic loading of R and Python

No language is linked into the kernels. Each is loaded when a session starts, so one build works with every version, and a missing R gives a clear message.

| | Loads | In |
|---|---|---|
| **Elara** | `R.dll`, `libR.so` or `libR.dylib`, from `rHome` | `native/src/elara/r/r_dynlib` |
| **Carpo** | The newest `python3NN.dll`, `libpython3.*` in `pythonHome` | `native/src/carpo/py/py_dynlib` |
| **Callisto** | Stata's shared library, there since Stata 17 | `native/src/callisto/stata/stata_dynlib` |

- **R on Windows** is started with Elara's own `ReadConsole`, so that `readline()` works. That needs R 4.2.
- **Python**: only its stable C API is used.
- **Stata** documents no interface. Callisto uses the six functions that Stata's own pystata uses.
- **Linux and macOS**: packages look for the shared library by name. So Themisto sets `LD_LIBRARY_PATH` or `DYLD_LIBRARY_PATH` before the kernel starts. From inside, it is too late.

## Find your way in the C++

| To change | Look in |
|---|---|
| How code is run, and messages made | `adrastea/core/` |
| Sockets and threads of a kernel | `adrastea/transport/` |
| What R, Python or Stata does | `interpreter_r.cpp`, `interpreter_py.cpp`, `interpreter_stata.cpp` |
| Creating, stopping and restarting | `themisto/session_registry` |
| The queue of cells | `themisto/cell_queue` |
| Several clients, and output kept for them | `themisto/session_hub` |
| HTTP and WebSocket | `themisto/http_api`, `themisto/ws_relay` |
| Variables, tables and packages | `themisto/session_asks` |
| Shiny apps | `themisto/app_host`, `themisto/app_proxy` |
| Jobs, history, warm kernels | `themisto/jobs`, `history_store`, `warm_kernels` |

All are under `native/src/`, with public headers in `native/include/`. [Development](../development.md#where-things-are) has the rest of the repository.

## Read next

| | |
|---|---|
| [Protocol](../protocol.md) | Every message and address |
| [The kernels](../kernels.md) | What each kernel can do |
| [Development](../development.md) | Test and debug a change |
| [C++ usage](../cpp-usage.md) | Write a kernel |

From others: [Jupyter's messaging protocol](https://jupyter-client.readthedocs.io/en/stable/messaging.html), which the kernels speak, and the [ZeroMQ guide](https://zguide.zeromq.org/), on the sockets they use.
