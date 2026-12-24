# Jovian

[![CI](https://github.com/damurka/jovian/actions/workflows/ci.yml/badge.svg?event=pull_request)](https://github.com/damurka/jovian/actions/workflows/ci.yml)

Run **R**, **Python** and **Stata** from Node.js and Electron. You send code, and get back text, results, plots and errors as they come.

Every session is a process of its own. A slow one holds up no other, and one that crashes takes nothing else down.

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

The parts are named after moons of Jupiter:

| Name | Is |
|---|---|
| **Jovian** | This npm package |
| **Themisto** | Starts and watches the kernels, and passes on what they say |
| **Elara** | The R kernel, with its R code, [hera](packages/hera/README.md), inside |
| **Carpo** | The Python kernel |
| **Callisto** | The Stata kernel, for Stata 17 and newer |
| **Adrastea** | The C++ that they share |

[Architecture](docs/architecture/overview.md) shows how they work together.

## Install

```bash
npm install @damurka/jovian
```

That is all of Jovian, ready to run. You need no compiler, and nothing is installed into your R or Python.

You also need **Node.js 22.13 or newer**, and the languages you want to run:

| To run | Have this on the computer |
|---|---|
| **R** | R 4.2 or newer |
| **Python** | Python 3 |
| **Stata** | Stata 17 or newer, with a licence |

Jovian finds them by itself. To use a certain one, see [R, Python and Stata environments](docs/guides/environments.md).

### Where it runs

| System | |
|---|---|
| **Windows** | 10 and 11, 64-bit |
| **macOS** | 14 or newer, Apple silicon and Intel |
| **Linux** | Ubuntu 24.04 or as new (glibc 2.39), x64 and arm64 |

On anything else, such as Windows on ARM, [build it from source](docs/building.md#using-your-own-build).

### Good to know

- **Don't install with `--omit=optional`.** The part for your system would be left out.
- **`import` or `require()`**, both work.
- **R tables as HTML** need the R package `IRdisplay`. Without it, they show as text.
- **Linux** needs `libuuid`, which nearly every system has.

## Features

- **R, Python and Stata**, with one API. Each session is a process of its own.
- **Everything the code produces**, as it comes: text, results, plots, errors.
- **[Interrupting](docs/guides/interrupting.md)** stops the code and keeps the variables.
- **[Questions](docs/guides/interactive-input.md)** from `readline()` and `input()`, answered by your app.
- **Completion and help**, also while code runs.
- **[Crashes](docs/guides/sessions-lifecycle.md#crashes)** noticed at once, and a restart under the same id.
- **[Sessions that go on](docs/guides/sessions-lifecycle.md#finding-a-session-again)** when your app reloads or ends.
- **[Installing packages](docs/guides/packages.md)** around the sessions that use them.
- **[A debugger for R](docs/guides/debugging.md)**, and [comms](docs/guides/comms.md) between R and your app.
- **[A notebook page](docs/guides/notebook.md)**, and [hosting for Shiny apps](docs/guides/hosting.md).
- **[A server](docs/guides/server.md)** for browsers, other computers, Jupyter clients and JupyterHub, when you turn it on. Until then only your program gets in.
- **[Jupyter](docs/guides/jupyter.md)**: Jovian's kernels run there, and Jupyter's kernels run here.

## Environment variables

You can leave all of these alone.

| Variable | Meaning |
|---|---|
| `R_HOME` | The R to use, when `rHome` is not passed. |
| `PYTHONHOME` | The Python to use, when `pythonHome` is not passed. |
| `STATA_HOME` | The Stata to use, when `stataHome` is not passed. |
| `JOVIAN_NATIVE_DIR` | The folder with the kernels, if you [built them yourself](docs/building.md#using-your-own-build). |
| `JOVIAN_LOG_LEVEL` | How much Jovian prints: `trace`, `debug`, `info`, `notice` (default), `warn`, `error` or `silent`. `debug` shows what the kernels print, too. |
| `JOVIAN_KERNEL_OUTPUT` | Set it to show only what the kernels print. |
| `ELARA_LOG_LEVEL` | How much the R kernel logs: `debug`, `info` (default), `warning` or `error`. `ADRASTEA_LOG=1` adds every Jupyter message. |
| `ARK_PATH` | Where Ark is, for `kernelType: 'ark'`. |

## Documentation

**<https://damurka.github.io/jovian/>** has all of it, with search. The same pages here:

| | |
|---|---|
| **Start** | [Your first session](docs/getting-started.md) · [R, Python and Stata environments](docs/guides/environments.md) · [Installing packages](docs/guides/packages.md) · [Notebook page](docs/guides/notebook.md) · [Examples](examples/README.md) · [Troubleshooting](docs/troubleshooting.md) |
| **Sessions** | [Lifecycle](docs/guides/sessions-lifecycle.md) · [Interactive input](docs/guides/interactive-input.md) · [Interrupting](docs/guides/interrupting.md) · [History](docs/guides/history.md) · [Comms](docs/guides/comms.md) · [Debugging R](docs/guides/debugging.md) |
| **Servers** | [Themisto as a server](docs/guides/server.md) · [Hosting Shiny apps](docs/guides/hosting.md) · [Jovian and Jupyter](docs/guides/jupyter.md) |
| **Other languages** | [Writing a wrapper](docs/guides/writing-a-wrapper.md) · [From C++](docs/cpp-usage.md) |
| **Reference** | [SessionManager](docs/api/README.md) · [Session](docs/api/session.md) · [Types](docs/api/types.md) · [Protocol](docs/protocol.md) · [The kernels](docs/kernels.md) |
| **Contributing** | [How to](CONTRIBUTING.md) · [Architecture](docs/architecture/overview.md) · [Building](docs/building.md) · [Development](docs/development.md) · [Playground](docs/guides/playground.md) · [Releasing](docs/releasing.md) |

## Licence

[MIT](LICENSE). Adrastea began as a fork of QuantStack's xeus and xeus-zmq, under the BSD 3-Clause licence. [Third-party notices](THIRD_PARTY_NOTICES.md) has their notice, and those of the libraries in the programs.

## Contributing

Issues and pull requests are welcome. [Contributing](CONTRIBUTING.md) takes you through your first change.
