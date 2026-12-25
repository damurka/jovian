# R, Python and Stata environments

Jovian uses the R, Python and Stata that are on the computer, and finds them by itself. Name one when it matters: each session can use another version, and so can a session that you restart.

## R

On Windows, `readline()` needs R 4.2 or newer. On Linux, R must have its shared library (`--enable-R-shlib`), which packaged R does.

```typescript
await manager.createSession({
    kernelType: 'r',
    rHome: 'C:/Program Files/R/R-4.6.0',
    rLibs: 'D:/r-libs',
    workingDirectory: 'D:/projects/analysis',
});
```

Every option may be left out:

| Option | Effect |
|---|---|
| `rHome` | Which R. `R RHOME` in a terminal prints yours. |
| `rLibs` | A library to look in first. |
| `pandocPath` | The folder of pandoc, for R Markdown. |
| `rPath` | Windows: the folder of `R.dll`, if it isn't `<rHome>/bin/x64`. |

Jovian installs nothing into your R, and a new session has only R's base packages loaded. [Working with R](with-r.md) says what shows, and how.

## Python

```typescript
await manager.createSession({
    kernelType: 'python',
    pythonHome: '/usr',
    venvPath: '/projects/analysis/.venv',
});
```

| Option | Effect |
|---|---|
| `pythonHome` | Which Python. Find yours with `python -c "import sys; print(sys.base_prefix)"`. |
| `venvPath` | A virtual environment whose packages the session can import. |
| `pythonPath` | More folders to import from (`PYTHONPATH`). |

> [!TIP]
> **Using a virtual environment?** Give it as `venvPath`, and let `pythonHome` name the Python it was **made from**. A virtual environment has no Python library of its own, so it can't be `pythonHome`.

**Python must have its shared library.** Most have. Some builds on Linux and from pyenv don't, unless they were built with `--enable-shared`.

## Stata

You need Stata 17 or newer, installed and licensed.

```typescript
await manager.createSession({
    kernelType: 'stata',
    stataHome: 'C:\\Program Files\\StataNow19',
    stataEdition: 'se',
});
```

| Option | Effect |
|---|---|
| `stataHome` | The folder with Stata's executable. Left out: `$STATA_HOME`, else the newest Stata found. |
| `stataEdition` | `'mp'`, `'se'` or `'be'`, when there is more than one. Left out: the first of these that is there. |

Your ado-files, `profile.do`, `sysdir` and `adopath` work as in Stata itself.

## If a session doesn't start

`createSession()` rejects with `Kernel process exited before it could register …`. The reason is in what the kernel printed on stderr:

| It says | It means |
|---|---|
| `No python3NN.dll was found …`, `No libpython3.* was found …` | There is no Python at `pythonHome`, it is a virtual environment, or it has no shared library. |
| `No Stata shared library found in <dir> …` | Stata 16 or older, or another folder. |
| `Stata … could not start: Cannot find license file` | Stata has no licence. |

[Troubleshooting](../troubleshooting.md) has more of them.

## Choosing at runtime

To let people choose, or to insist on a version, ask Jovian what is there:

```ts
import { listPythonInstallations, findRuntime } from '@damurka/jovian';

// Every installation, best first
const pythons = await listPythonInstallations();

// The one to use: the first that works and is new enough
const r = await findRuntime('r', { minVersion: '4.1.0' });

// The one a user chose. It is returned even if it is too old, so that you can tell them
const chosen = await findRuntime('python', { home: settings.pythonPath, minVersion: '3.10' });
```

There are `listRInstallations()` and `listStataInstallations()` too. If none is new enough, `findRuntime()` gives the first it found: look at `usable` and `meetsMinimum`.

| Field | |
|---|---|
| `home`, `version`, `label` | Where it is, and what to show people |
| `usable`, `problem` | Whether Jovian can run it, and if not, why, in words for people |
| `source` | How it was found: `setting` (your `home`), `env`, `path`, `registry`, `launcher` (Windows' `py`) or `folder` |
| `executable` | Python only: its program |
| `editions`, `licensed` | Stata only |

They are found in this order:

- **R**: `$R_HOME`, `R` on the `PATH`, the Windows registry, the usual folders.
- **Python**: `$PYTHONHOME`, the default of Windows' `py`, `python3` and `python` on the `PATH`, pyenv's and conda's, then the others that `py` knows.
- **Stata**: licensed ones first, then the newest, StataNow before Stata.

Without JavaScript, ask `themisto` itself, or [`GET /runtimes/:what`](../protocol.md#get-runtimeswhat) of one that runs:

```bash
themisto --find python --min-version=3.10
```

## Next

[Working with R](with-r.md), [Python](with-python.md) or [Stata](with-stata.md) goes on from here. [Installing packages](packages.md) makes sure the R and Python packages your application needs are there.
