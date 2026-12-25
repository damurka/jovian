# Jovian and Jupyter

Use Jovian's R, Python and Stata kernels in JupyterLab, Jupyter Notebook, VS Code or nbconvert.

```mermaid
flowchart LR
    lab["JupyterLab, VS Code,<br>nbconvert"] --> jk["Elara, Carpo, Callisto"]
    jov["Your app with Jovian"] --> ip["ipykernel, IRkernel<br>and others"]
```

This page adds the kernels to the Jupyter you have. To run Jovian **in place of** a Jupyter server, or under JupyterHub, see [As a Jupyter server](jupyter-server.md).

It works the other way round too: to run a kernel installed for Jupyter **in Jovian**, see [Kernels](../kernels.md#any-installed-jupyter-kernel-kerneltype-jupyter).

## Add the R kernel to Jupyter

**1. Find two folders.** The kernel is in Jovian's package for your system, `node_modules/@damurka/jovian-<os>-<cpu>/bin`. This prints the other one, R's:

```sh
R RHOME
```

**2. Write a file** `elara/kernel.json` with those folders in it:

```json
{
  "argv": ["C:/app/node_modules/@damurka/jovian-win32-x64/bin/elara.exe",
           "-f", "{connection_file}",
           "--r-home", "C:/Program Files/R/R-4.6.0"],
  "display_name": "R (Elara)",
  "language": "R",
  "interrupt_mode": "message"
}
```

On Linux, add `"env": { "LD_LIBRARY_PATH": "<R's folder>/lib" }`. On macOS it is `DYLD_LIBRARY_PATH`.

**3. Tell Jupyter about it:**

```sh
jupyter kernelspec install elara --user --name elara
```

**4. Use it.** "R (Elara)" is in JupyterLab's launcher now. In a terminal:

```sh
jupyter console --kernel elara
jupyter execute --kernel_name=elara analysis.ipynb
```

> [!IMPORTANT]
> Keep `"interrupt_mode": "message"`. Without it, the Stop button does nothing on Windows.

To remove it: `jupyter kernelspec remove elara`.

## Python and Stata

The same steps, with another program and `language`:

| Kernel | In `argv`, after `-f {connection_file}` | `language` |
|---|---|---|
| `elara` | `--r-home <R's folder>` | `R` |
| `carpo` | `--python-home <base Python's folder>` | `python` |
| `callisto` | `--stata-home <Stata's folder>` | `stata` |

There are more options, if you need them:

- `elara`: `--r-path`, `--r-libs`, `--pandoc-path`
- `carpo`: `--python-path`, `--venv-path`
- `callisto`: `--stata-edition`, with `mp`, `se` or `be`

## From a source checkout

One command writes all three files, after `npm run build`:

```sh
npm run jupyter:kernelspec
jupyter kernelspec install kernelspec/elara --user --name elara
```

It skips a language that isn't installed. `--only=r` writes just one. Run it again when you move R or the build.

## From Python code

```python
from jupyter_client.manager import KernelManager

km = KernelManager(kernel_name="elara")
km.start_kernel()
kc = km.client()
kc.start_channels()
kc.wait_for_ready(timeout=40)
kc.execute_interactive("mean(c(1, 2, 3))")
kc.stop_channels()
km.shutdown_kernel()
```

## What works

| In Jupyter | Only with Jovian's library |
|---|---|
| Results, plots and errors | Finding and restarting crashed sessions |
| Completion and help | Completion while R is busy |
| `readline()` and `input()` | Installing packages around running sessions |
| Stop and restart | Starting Shiny apps |
| [Debugging R](debugging.md) | `View()` and the variables list |

The kernels were tested on Windows with `jupyter_client` 8.10 and `nbclient`: many starts in a row, whole notebooks, interrupting and completion. JupyterLab's own pages were not part of that test.

## If the kernel fails to start

`cannot bind tcp://127.0.0.1:<port>: Address in use` means that another program took the port just then. Start the kernel again, and Jupyter chooses new ones.

For anything else, see [Troubleshooting](../troubleshooting.md).
