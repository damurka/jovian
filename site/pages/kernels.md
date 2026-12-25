# The kernels: Elara (R), Carpo (Python) and Callisto (Stata)

A kernel is the program that runs your code. There is one for each language, and each session has its own. This page says what each can do, what your code can use in it, and where they differ.

## Which can do what

| | Elara (R) | Carpo (Python) | Callisto (Stata) |
|---|---|---|---|
| Needs | R 4.2 or newer | Python 3 with its shared library | Stata 17 or newer, licensed |
| Plots | Yes | Not yet | Yes |
| HTML results | Yes | Not yet | No |
| Names completed | Yes | Yes | Yes |
| Help | R's help pages | Signature and docstring | `describe`, `summarize`, `which` |
| `readline()`, `input()` | Yes | Yes | No |
| [Comms](guides/comms.md) | Yes | No | No |
| [Debugger](guides/debugging.md) | Yes | No | No |
| Between cells | `later` callbacks go on | Threads and asyncio tasks go on | Nothing runs |
| Printed errors | On stderr | On stderr | All on stdout |

**The same for all**

- **One cell at a time.** For work side by side, use several sessions, or your language's own tools: `future` in R, threads or process pools in Python, Stata/MP.
- **Interrupting** works in all three, but not [inside a long call into C code](guides/interrupting.md#limits).
- **Variables stay** from one cell to the next, until you restart.

Another language? [Any kernel installed for Jupyter](#any-installed-jupyter-kernel-kerneltype-jupyter) works too.

## Elara (R)

### What a cell shows

- **Its last value**, if it is visible, as R's console prints it.
- **Everything printed**, as it is written. Messages and warnings go to stderr.
- **Plots**, each when it is complete. A later cell can add to a plot, as in R's console.
- **An error**, with the calls that led to it. What comes after it in the cell doesn't run.

Code runs in the global environment. `options(warn)`, `options(error)`, `warnings()` and `traceback()` work as in R.

A data frame is text, as in R's console. **To show it as HTML**, use `.elara.display(x)`, with the R package `IRdisplay`. Widgets, such as plotly's, come as HTML.

**To change the kind of plot:**

```r
options(jupyter.plot_mimetypes = "image/svg+xml")   # or image/jpeg, application/pdf
```

**To show something of your own:**

```r
.elara.display_data(list("text/html" = "<b>hi</b>"))
.elara.clear_output()
```

### Completion, inspection, is_complete

While a cell runs, R itself can't answer. So a **second R** does: it completes names and shows the help of functions in packages. The help of an object that only your session has waits for the cell.

It starts when a cell has run for a second, and ends after ten minutes without use. Sessions with the same R share it. `new SessionManager({ busyHelper: false })` turns it off.

An answer from it has `'helper'` in `metadata['jovian/answered-by']`.

### Between cells

Callbacks from [`later`](https://r-lib.github.io/later/), promises, and httpuv servers such as plumber go on while no cell runs. What they print belongs to the latest cell.

### Shiny

[`session.r.createShiny()`](api/session.md#shiny-sessionr) starts an app. The session is busy until the app ends. `interrupt()` ends it and keeps the session.

### The kernel's R code (`hera`)

Part of Elara is written in R, and is named `hera`. It is inside the kernel, so nothing is installed. It is attached as `tools:jovian`, and all its names start with a dot, so it hides none of yours:

- **`.elara.*` is for you**: `.elara.display()`, `.elara.display_data()`, `.elara.update_display_data()`, `.elara.clear_output()`, `.elara.CommManager`, `.elara.host_ask()`, `.elara.host_notify()`.
- **`.jv.*` is the kernel's own.**
- **`View()`** asks your app to show the data.

Before Jovian 0.2.6 it was an R package. If one is left in your library, it isn't used. To change `hera`, edit `packages/hera` and run `npm run build:native`.

## Carpo (Python)

### What a cell shows

- **Its last value**, as Python's prompt shows it, unless it is `None`.
- **Everything printed**, as it is written, also by a thread that goes on after the cell.
- **An error**, with its traceback.

Code runs in `__main__`. Results are text only: matplotlib figures don't show yet.

### Threads, asyncio and processes

**`await` works at the top of a cell:**

```python
import asyncio
await asyncio.sleep(1)
```

Tasks you start go on after the cell, on the session's own event loop. `asyncio.run()` works too, and so do threads.

**Processes** work with `multiprocessing`, `ProcessPoolExecutor` and `subprocess`. On Windows and macOS, a worker can't see functions made in a cell. Put them in a module.

### Completion, inspection, is_complete

All three are answered **while a cell runs**. Completed functions come with their bracket: `print(`.

### Virtual environments

Pass the environment as `venvPath`, and the Python it was made from as `pythonHome`. See [Environments](guides/environments.md#python). `sys.executable` is the environment's own Python then.

## Callisto (Stata)

### What a cell shows

- **What its commands print**, as they print it. The commands themselves are not repeated.
- **Graphs** that it draws, each as a PNG.
- **An error**, with Stata's return code as its name: `r(111)`.

A cell is run as if you had typed it at Stata's prompt. A `local` from one cell is there in the next, and comments, `///`, loops, `program define` and `#delimit ;` all work. Your `r()` results are never changed.

### The dataset

Your app can read the data in memory with [`session.stata`](api/session.md#the-stata-dataset-sessionstata). It comes straight from Stata, not from printed output: 10 000 rows of 10 variables take 0.2 to 0.4 seconds.

### Completion, inspection, is_complete

| You type | You get |
|---|---|
| The first word | Commands: Stata's, your ado-files, your programs |
| Another word | Variables, then scalars |
| `$` or `` ` `` | Global or local macros |
| `r(`, `e(`, `s(` | The stored results |

Help shows `describe` and `summarize` for a variable, the value of a scalar or a global, and what `which` says of a command. Only `isComplete()` is answered while a cell runs.

### What doesn't work

- Questions with `_request()`
- Comms
- `python:` blocks

## Any installed Jupyter kernel (`kernelType: 'jupyter'`)

Julia, Java, C#, ipykernel: any kernel installed for Jupyter runs in Jovian too. Give its name:

```js
const session = await manager.createSession({ kernelName: 'python3' });
```

To see which there are:

```js
import { listJupyterKernels } from '@damurka/jovian';

for (const kernel of await listJupyterKernels()) {
    console.log(kernel.name, kernel.language, kernel.usable);
}
```

They are looked for where Jupyter looks. `usable: false` means that the program of the kernel is missing.

You get cells, output, errors, completion, help and interrupts, as far as the kernel itself has them. Variables, `View()`, Shiny and the second R are only for Jovian's own.

To start one that is not installed, pass `kernelType: 'jupyter'` with `kernelArgv`, `kernelEnv` and `kernelInterruptMode`, as in its `kernel.json`.

## Ark (R, Posit's kernel) -- experimental

[Ark](https://github.com/posit-dev/ark) is the R kernel of Positron. Try it in place of Elara:

```js
const session = await manager.createSession({ kernelType: 'ark' });
```

It doesn't come with Jovian. It is looked for in `arkPath`, `$ARK_PATH`, Positron, and the `PATH`.

Running code, plots, interrupting and restarting work. These don't:

- completion and help: Ark answers them in a way of Positron's own;
- telling an interrupted cell from a finished one: it reports success.

<details>
<summary>Elara and Ark, measured</summary>

On Windows with R 4.6 and Ark 0.1.252, one run each, October 2026. Run it yourself with `examples/benchmarks/elara-vs-ark.ts`.

| | Elara | Ark |
|---|---|---|
| Start, up to the first result | 267 ms | 428 ms |
| `1+1`, median of 30 | 0.8 ms | 10.0 ms |
| 200 000 lines of output | 0.69 s | 1.96 s |
| 10 MB in one `cat()` | 240 ms | 258 ms |
| Delay of a line printed now and then | under 1 ms | 51 ms |
| 25 000 pairs of `cat()` and `message()` | 0.77 s | 1.45 s |

Under Positron's own supervisor, Kallichore 0.1.68:

| | Elara | Ark |
|---|---|---|
| Start | 0.55 s | 0.82 s |
| `1+1` | 0.5 ms | 8.6 ms |
| 200 000 lines | 0.63 s | 1.88 s |
| 10 MB in one write | 166 ms | 172 ms |
| 25 000 pairs of `cat()` and `message()` | 0.76 s | 1.55 s |

Kallichore itself failed twice in its ZeroMQ library while a script ended sessions. The cause is not known.

</details>

## How a kernel is started

You need this only to start one by hand, or to work on Jovian.

| | Command line | Used by |
|---|---|---|
| **By Themisto** | `--registration-ip`, `--registration-port`, `--key`, `--registration-id` | Your sessions. The kernel opens ports of its own and reports them |
| **With a connection file** | `-f <file>` | [Jupyter](guides/jupyter.md). The kernel uses the ports in the file |

Both take the options of the language:

| Kernel | Options |
|---|---|
| Elara | `--r-home`, `--r-path`, `--r-libs`, `--pandoc-path` |
| Carpo | `--python-home`, `--python-path`, `--venv-path` |
| Callisto | `--stata-home`, `--stata-edition` |

What a kernel prints outside of a cell appears on Themisto's stderr, after `[elara]`, `[carpo]` or `[callisto]`.

[Architecture](architecture/overview.md) says how they work inside. [C++ usage](cpp-usage.md) says how to write one.
