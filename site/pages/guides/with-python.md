# Working with Python

What Python code does in Jovian, and what it doesn't do yet.

```js
const session = await manager.createSession({
    kernelType: 'python',
    venvPath: '/projects/analysis/.venv',
    workingDirectory: '/projects/analysis'
});
```

Leave out `venvPath` to use the Python that Jovian finds. With an environment made from another Python, [say which](environments.md#python).

## What shows

| Python code | You get |
|---|---|
| `x` as the last line | `execute_result`, as Python's prompt shows it |
| `x` before the last line | Nothing. Use `print()` |
| `print()` | Text on `stdout` |
| Warnings, `logging`, `sys.stderr` | Text on `stderr` |
| An error | `error`, with the traceback |

## Not yet

This is plain Python, not IPython. If your code comes from a Jupyter notebook, look here first:

| In Jupyter | In Jovian |
|---|---|
| Matplotlib figures appear | They don't yet. Save them: see below |
| A pandas table is HTML | It is text. To show it, use [`readTable()`](data.md) |
| `%matplotlib`, `%time` and other `%` commands | A syntax error |
| `!pip install …` | A syntax error. See [Packages](#packages) |
| `display(x)`, widgets | Not there |

> [!TIP]
> Need any of these? Install `ipykernel`, and run it with Jovian: `createSession({ kernelName: 'python3' })`. It is [Jupyter's own kernel](../kernels.md#any-installed-jupyter-kernel-kerneltype-jupyter), with all of the above.

## Show a figure

Print the picture as text, with something in front that you can recognize:

```js
await session.execute(`
import base64, io
import matplotlib
matplotlib.use("Agg")                    # draw without a window
import matplotlib.pyplot as plt

def send(figure):
    file = io.BytesIO()
    figure.savefig(file, format="png", dpi=144)
    print("PNG:" + base64.b64encode(file.getvalue()).decode())
    plt.close(figure)
`);

const { output } = await session.execute(`
figure, axes = plt.subplots()
axes.plot([1, 4, 9])
send(figure)
`);
const text = output.filter((m) => m.msgType === 'stream').map((m) => m.content.text).join('');
const png = /^PNG:(.+)$/m.exec(text)[1];               // base64, for an <img> or a file
```

Or save to a file, and let your app read it.

## Get data out

```js
const result = await session.execute('import json; print(json.dumps({"mean": 15.4}))');
```

Join the text of `result.output`, and read it with `JSON.parse()`. For a single value, use [`userExpressions`](running-code.md#get-a-value-not-text). For a DataFrame, use [`readTable()`](data.md).

## Packages

Give your app an environment of its own, and let Jovian fill it:

```js
await manager.ensurePythonEnvironment(python.executable, venvDir);
await manager.ensurePythonPackages(venvDir, { requirements: ['pandas>=2', 'matplotlib'] });
```

[Installing packages](packages.md#installing-python-packages) has the whole program.

## async, threads and processes

**`await` works at the top of a cell:**

```python
import asyncio
await asyncio.sleep(1)
```

**Threads and tasks go on after the cell.** What they print still arrives, as `'stdout'`:

```python
import threading, time

def work():
    time.sleep(2)
    print("Done")

threading.Thread(target=work).start()
```

**For several processors**, use `ProcessPoolExecutor` or `multiprocessing`. On Windows and macOS, put the function in a file and import it. A function made in a cell can't be found by the other process.

## Help while code runs

`complete()`, `inspect()` and `isComplete()` answer at once, even while a cell runs. So [an editor](console.md) stays quick.

## Next

- [Variables and tables](data.md)
- [Interactive input](interactive-input.md): `input()`
- [The kernel behind it](../kernels.md#carpo-python)
