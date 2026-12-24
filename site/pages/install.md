# Install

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

Jovian finds them by itself. To use a certain one, see [R, Python and Stata environments](guides/environments.md).

## Where it runs

| System | |
|---|---|
| **Windows** | 10 and 11, 64-bit |
| **macOS** | 14 or newer, Apple silicon and Intel |
| **Linux** | Ubuntu 24.04 or as new (glibc 2.39), x64 and arm64 |

On anything else, such as Windows on ARM, [build it from source](building.md#using-your-own-build).

## Good to know

- **Don't install with `--omit=optional`.** The part for your system would be left out.
- **`import` or `require()`**, both work.
- **R tables as HTML** need the R package `IRdisplay`. Without it, they show as text.
- **Linux** needs `libuuid`, which nearly every system has.

## Environment variables

You can leave all of these alone.

| Variable | Meaning |
|---|---|
| `R_HOME` | The R to use, when `rHome` is not passed. |
| `PYTHONHOME` | The Python to use, when `pythonHome` is not passed. |
| `STATA_HOME` | The Stata to use, when `stataHome` is not passed. |
| `JOVIAN_NATIVE_DIR` | The folder with the kernels, if you [built them yourself](building.md#using-your-own-build). |
| `JOVIAN_LOG_LEVEL` | How much Jovian prints: `trace`, `debug`, `info`, `notice` (default), `warn`, `error` or `silent`. `debug` shows what the kernels print, too. |
| `JOVIAN_KERNEL_OUTPUT` | Set it to show only what the kernels print. |
| `ELARA_LOG_LEVEL` | How much the R kernel logs: `debug`, `info` (default), `warning` or `error`. `ADRASTEA_LOG=1` adds every Jupyter message. |
| `ARK_PATH` | Where Ark is, for `kernelType: 'ark'`. |

Next: [your first session](getting-started.md).
