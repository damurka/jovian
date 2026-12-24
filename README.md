# Jovian

[![CI](https://github.com/damurka/jovian/actions/workflows/ci.yml/badge.svg?event=pull_request)](https://github.com/damurka/jovian/actions/workflows/ci.yml)

Jovian runs **R**, **Python** and **Stata** as supervised Jupyter kernels that you can drive from Node.js and Electron. Every session is its own operating-system process with its own embedded interpreter, so one session blocking on a long call (a Shiny app, a slow loop) never starves another, and a kernel that crashes takes only its own session with it.

```typescript
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();

const r = await manager.createSession({ kernelType: 'r', workingDirectory: '/projects/analysis' });
const result = await r.execute('x <- 1:10; mean(x)');
console.log(result.success, result.output);

const py = await manager.createSession({ kernelType: 'python' });
console.log((await py.execute('sum(range(1, 11))')).success);

const stata = await manager.createSession({ kernelType: 'stata' });
await stata.execute('sysuse auto, clear\nregress price mpg weight');

await manager.stopAll();
```

The pieces are named after moons of Jupiter:

| Name | Role |
|---|---|
| **Jovian** | This npm package: a TypeScript client (`lib/`) over the native binaries below. |
| **Adrastea** | Language-neutral Jupyter kernel framework — wire protocol, ZMQ transport, request loop, the abstract `Interpreter` interface (`native/`, a static library). |
| **Elara** | The R kernel: embeds R on top of Adrastea (`elara` / `elara.exe`). It carries [hera](packages/hera), the kernel's own R code (execution, rich output, completion, inspection, comms), built into it: nothing is installed into R, and a session loads no R package besides R's own until your code does. |
| **Carpo** | The Python kernel: embeds CPython on top of Adrastea the same way (`carpo` / `carpo.exe`). |
| **Callisto** | The Stata kernel: embeds Stata 17+ through the shared library Stata ships for its Python integration (`callisto` / `callisto.exe`). |
| **Themisto** | The kernel supervisor: spawns and monitors one kernel process per session and re-exposes sessions over HTTP + WebSocket (`themisto` / `themisto.exe`). |

## Install

```bash
npm install @damurka/jovian
```

The package ships **prebuilt** `themisto`, `elara`, `carpo` and `callisto` binaries — no compiler, CMake or vcpkg — for **Windows x64**, **Linux x64 and arm64**, and **macOS x64 (Intel) and arm64 (Apple Silicon)**. Windows on ARM and 32-bit ARM Linux are not supported (there is no ARM64 R for Windows yet); [build from source](docs/building.md#using-your-own-build) there. npm installs the matching `@damurka/jovian-<os>-<cpu>` package automatically as an optional dependency, so do not install with `--omit=optional` / `--no-optional`. Node.js ≥ 22.13 is required. The package is an ES module: use `import` (in a project with `"type": "module"`, or `.mjs`/`.mts` files), or `require()` it from CommonJS on Node 22.13+.

What you must already have on the machine:

- **R** (4.2 or newer; a build with a shared library, which the CRAN/Posit binaries and distribution packages are) for R sessions. If `rHome` is not passed, it is found from `$R_HOME`, then `R RHOME` (R on `PATH`), then the Windows registry, then the usual install locations (Program Files, the R framework and Homebrew on macOS, `/opt/R/<version>`, `/usr/lib/R`), skipping anything that is not an R installation; pass `rHome` to choose a specific installation. What is found is reused for the rest of the process, and relative paths in any option are taken from the calling process's working directory. You do not need to install any R packages: the R kernel carries its own R code ([hera](packages/hera)) and installs nothing into R, so a first R session starts straight away, offline too, and leaves your R library as it was. Showing data frames, HTML widgets and help as HTML uses the CRAN package `IRdisplay` when it is installed (it is loaded only then); without it they are shown as text.

- **Python 3** with its shared library (optional, for Python sessions); if `pythonHome` is not passed, it is found from `$PYTHONHOME`, then the first `python3` / `python` on `PATH` (its `sys.base_prefix`); pass `pythonHome` to choose one.
- **Stata 17 or newer**, licensed (optional, for Stata sessions); any edition (MP, SE, BE) and StataNow. If `stataHome` is not passed, it is found from `$STATA_HOME`, then the newest Stata in the standard location (`Stata19`, `StataNow19`, … under Program Files; `/Applications/Stata*`; `/usr/local/stata*`); pass `stataHome` (the directory holding Stata's executable) to choose one, and `stataEdition` when that directory has more than one edition.
- **Linux:** `libuuid` (`libuuid1`, present on nearly every system) and a glibc at least as new as the one the binaries were built against (Ubuntu 24.04's, 2.39). On an older distribution, [build from source](docs/building.md).
- **macOS:** 14 or newer.
- **Windows:** 10 or 11, 64-bit. The Visual C++ runtime the binaries use ships with them, so the Visual C++ Redistributable does not have to be installed.

## Features

- **Three kernels, one API.** R (Elara), Python (Carpo) and Stata (Callisto), chosen per session with `kernelType`.
- **Execution** with streaming stdout/stderr, `execute_result`, rich `display_data` (R plots arrive as `image/png`), `update_display_data`, `clear_output`, and structured errors with tracebacks.
- **Interactive input.** `input()` (Python) and `readline()` (R) round-trip over the Jupyter stdin channel; see [the input guide](docs/guides/interactive-input.md).
- **Sessions that survive a reload.** With `persistent: true` the supervisor outlives your process; the next `SessionManager` finds it again (`listSessions()`, `attachSession()`), and it stops itself after an hour with no client. See [the API reference](docs/api/README.md#sessionmanager).
- **A locked-down supervisor.** Its HTTP and WebSocket API accepts only requests carrying the token it gave its parent, and nothing from a web browser. [Opening it up](docs/guides/server.md) -- to browsers, other machines, Jupyter clients or JupyterHub, with a token, a password or the hub's login -- is something you turn on. See [Protocol](docs/protocol.md#access).
- **Work that keeps going between cells.** Python threads and asyncio tasks keep running (and printing) after their cell, cells may use top-level `await`, and process pools work; R's `later` callbacks — httpuv, plumber, promises — run while the session is idle. Completion and inspection keep working while a cell runs: Python answers them itself, and for R a helper R process with the same packages attached does. See [the kernels page](docs/kernels.md).
- **Real interrupt.** `session.interrupt()` breaks running R and Python code (a sleeping call, a busy loop), not just the queue; the kernel keeps running afterwards. See [interrupting](docs/guides/interrupting.md).
- **Working directory.** `workingDirectory` is where the kernel process starts (`getwd()` / `os.getcwd()`); it survives restarts.
- **Protocol requests as methods.** `complete`, `inspect`, `isComplete`, `kernelInfo`, `commInfo`, `queryKernelHistory` — real Jupyter messages, answered by the kernel. See [API reference](docs/api/README.md).
- **Comms.** Open a comm to a kernel-side target, or receive kernel-initiated ones with `session.on('comm', ...)`. See [comms](docs/guides/comms.md).
- **`user_expressions` and `stop_on_error`.** Evaluate expressions after a cell succeeds; abort everything queued behind a failing cell.
- **Protocol-driven lifecycle.** `stop()` sends the kernel a real `shutdown_request` (`restart: false`), `restart()` one with `restart: true`; the kernel's `shutdown_reply` surfaces as an event and an orderly exit is never reported as a crash.
- **Crash detection in milliseconds.** The supervisor watches the OS process handle, with the ZMQ heartbeat as a backstop for a kernel that is alive but stuck. A crashed session can be `restart()`ed in place under the same session id.
- **Restart with different options.** Switch R or Python installations on restart; unchanged options are kept ([details](docs/guides/sessions-lifecycle.md)).
- **A browser playground** (Next.js) for exercising live sessions — see [`tools/playground`](tools/playground/README.md).
- **Standard Jupyter launch mode.** `elara`, `carpo` and `callisto` can also be started directly by `jupyter lab` / `jupyter console` via a generated kernelspec (`npm run jupyter:kernelspec`), no supervisor involved: [Jovian and Jupyter](docs/guides/jupyter.md).

## Environment variables

| Variable | Meaning |
|---|---|
| `R_HOME` | R installation to use when `rHome` is not passed; otherwise the library asks `R RHOME`. |
| `PYTHONHOME` | Python installation prefix when `pythonHome` is not passed; otherwise the library asks `python3` / `python` for its `sys.base_prefix`. |
| `STATA_HOME` | Stata directory when `stataHome` is not passed; otherwise the library looks in the standard install locations. |
| `JOVIAN_NATIVE_DIR` | Directory holding `themisto`, `elara`, `carpo` and `callisto`. Default: the installed `@damurka/jovian-<os>-<cpu>` package. Use it to run your own build ([building from source](docs/building.md#using-your-own-build)). |
| `JOVIAN_LOG_LEVEL` | How much the library prints: `trace`, `debug`, `info`, `notice` (the default), `warn`, `error` or `silent`. `debug` also shows the kernels' start-up output. See [the API reference](docs/api/README.md#sessionmanager). |
| `JOVIAN_KERNEL_OUTPUT` | Set to print the kernels' own `[elara]` / `[carpo]` / `[callisto]` start-up output. |
| `ELARA_LOG_LEVEL` | What the R kernel logs: `debug`, `info` (the default), `warning` or `error`, one line each (`[elara] info: loaded hera …`). Set to `debug` for you when the kernels' output is shown. `ADRASTEA_LOG=1` also logs every Jupyter message. |
| `ARK_PATH` | The `ark` executable for `kernelType: 'ark'` sessions; otherwise Positron's bundled one, or `ark` on `PATH`. |

## Building from source

You only need this to work on Jovian or to run it on a platform without a prebuilt package: [docs/building.md](docs/building.md) has the requirements per platform (Visual Studio on Windows, a compiler and vcpkg elsewhere), the build and test commands, and how to point the library at your own build.

```sh
npm install
npm run build   # native kernels into dist/native, then TypeScript into dist/lib
npm test
```

## Playground

A browser UI (Next.js) for driving real R and Python sessions, with completion (`Tab`) and inspection (`Shift+Tab`, double-click in the output):

```sh
npm run playground:install   # once — the playground has its own node_modules
npm run playground           # http://127.0.0.1:4173
```

See [`tools/playground/README.md`](tools/playground/README.md).

## Documentation

| | |
|---|---|
| [Getting started](docs/getting-started.md) | Building from source → your first R and Python session. |
| [Architecture](docs/architecture/overview.md) | Components, process and thread model, message flows. |
| [Themisto as a server](docs/guides/server.md) | Browsers, other machines, the Jupyter Server API, JupyterHub: who gets in, and how to open it. |
| [Protocol](docs/protocol.md) | Jupyter messages supported, Themisto's HTTP API and WebSocket frames. |
| [Hosting Shiny apps](docs/guides/hosting.md) | Themisto serves a folder of apps to visitors: it starts, watches and stops them. |
| [A wrapper in another language](docs/guides/writing-a-wrapper.md) | What a client library has to do, and what Themisto does for it; with a small one in Python. |
| [API reference](docs/api/README.md) | `SessionManager`, `Session`, `Comm`, options and result types. |
| Guides | [Interactive input](docs/guides/interactive-input.md) · [Interrupting](docs/guides/interrupting.md) · [Comms](docs/guides/comms.md) · [History](docs/guides/history.md) · [Session lifecycle](docs/guides/sessions-lifecycle.md) · [Jovian and Jupyter](docs/guides/jupyter.md) · [R, Python and Stata environments](docs/guides/environments.md) · [Playground](docs/guides/playground.md) |
| [Kernels](docs/kernels.md) | How Elara, Carpo and Callisto work, and where they differ. |
| [Building from source](docs/building.md) | Requirements per platform, build and test commands, using your own build. |
| [Development](docs/development.md) | Repo layout, build system, test layers, CI, debugging. |
| [Releasing](docs/releasing.md) | How the npm packages are built and published. |
| [Troubleshooting](docs/troubleshooting.md) | Real error messages and what causes them. |
| [C++ usage](docs/cpp-usage.md) | Using Adrastea from C++; writing a new language kernel. |

Runnable examples are in [`examples/`](examples): [`basic/simple-execute.js`](examples/basic/simple-execute.js) (one session) and [`advanced/two-sessions.js`](examples/advanced/two-sessions.js) (two concurrent sessions, one blocking), and [`interactive/ask-for-input.ts`](examples/interactive/ask-for-input.ts) (R's `readline()` and Python's `input()` answered at the terminal; see [the input guide](docs/guides/interactive-input.md)).

## Licence

MIT (`LICENSE`). Adrastea, the transport and kernel core, began as a fork of QuantStack's xeus and xeus-zmq, under the BSD 3-Clause licence: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) has their notice and those of the libraries the binaries link.

## Contributing

Issues and pull requests are welcome. [CONTRIBUTING.md](CONTRIBUTING.md) has the rules, and the [issue forms](https://github.com/damurka/jovian/issues/new/choose) ask for what is needed to reproduce a bug.
