# R, Python and Stata environments

Jovian does not bundle R or Python. Each session points at an installation you choose, so different sessions (or a restarted one) can use different versions.

## R

```typescript
await manager.createSession({
    kernelType: 'r',
    rHome: 'C:/Program Files/R/R-4.6.0',          // R_HOME — required
    rPath: 'C:/Program Files/R/R-4.6.0/bin/x64',  // Windows: where R.dll is (default: <rHome>/bin/x64)
    rLibs: 'D:/r-libs',                            // extra library path, where hera goes
    pandocPath: 'C:/tools/pandoc',                 // optional
});
```

| Option | Effect |
|---|---|
| `rHome` | Becomes `R_HOME` for the kernel. Find yours with `R RHOME` (or `Sys.getenv("R_HOME")` inside R). On Linux/macOS Elara loads `<rHome>/lib/libR.so` / `libR.dylib`; on Windows `R.dll` is found through `PATH`. |
| `rPath` | Windows: directory containing `R.dll`/`Rblas.dll`, prepended to the kernel's `PATH` *before* it starts (an executable's DLL imports are resolved at process load). Defaults to `<rHome>/bin/x64`. |
| `rLibs` | Sets `R_LIBS` and `R_LIBS_USER` (and `R_LIBS_SITE` on Windows). Packages — including `hera` — are looked up and auto-installed here. |
| `pandocPath` | Sets `RSTUDIO_PANDOC` and prepends the directory to `PATH`, so R Markdown-style rendering works without a system pandoc. |

### The `hera` package (built in)

Elara delegates code execution, rich output, completion, inspection and comms to `hera` (`packages/hera`), R code that is built into the kernel and loaded at start-up, as Ark carries its own R code. Nothing is installed into R and nothing has to be: `hera` imports no CRAN package, so a new session has only R's base packages loaded. As Ark's `tools:positron`, it is one locked environment on the search path, `tools:jovian`, and every name in it is dot-named: `.jv.*` are the kernel's own, `.elara.*` what notebooks and packages call (`.elara.display()`, `.elara.display_data()`, `.elara.clear_output()`, `.elara.cell_options()`, `.elara.host_ask()`, `.elara.host_notify()`, `.elara.CommManager`, ...). So it masks no function, a package's or base R's, and adds no namespace. `View()` is the kernel's (it asks the host to show the data), put in `utils` itself, as Ark does. Kernels before Jovian 0.2.6 loaded the same code as a namespace `hera` (`hera::display()`); a `hera` installed in your R library from older versions is not used.

`IRdisplay` (with `repr`), when installed, is loaded the first time something needs it: a data frame, an HTML widget, `.elara.display()`, `View()`. Without it these show as text.

For developing `hera`: edit `packages/hera` and rebuild the kernel (`npm run build:native`); a session always runs the copy built into its kernel. The kernel log (Themisto re-prints it with an `[elara]` prefix) says which it loaded: `loaded hera <version> (built in) as tools:jovian`.

### Notes

- **Shared library.** On Linux, R must be built with `--enable-R-shlib` (packaged R is). Elara fails with an actionable message if `libR.so` is not under `<rHome>/lib`.
- **R ≥ 4.2 on Windows** for `readline()` over the stdin channel; older R still runs code.
- **Encoding.** On Windows Elara switches R's locale to UTF-8 (`Sys.setlocale('LC_ALL', '.UTF-8')`) so UTF-8 content does not raise native-encoding warnings.
- The working directory is the process's — set `workingDirectory` rather than calling `setwd()` in every session if all your relative paths hang off one project folder.

## Python

```typescript
await manager.createSession({
    kernelType: 'python',
    pythonHome: '/usr',                       // the prefix that contains lib/libpython3.x.so (or python3NN.dll on Windows)
    venvPath: '/projects/analysis/.venv',     // optional: make this venv's packages importable
    pythonPath: '/projects/shared',           // optional: extra PYTHONPATH
});
```

| Option | Effect |
|---|---|
| `pythonHome` | Becomes `PYTHONHOME`. Carpo scans it for the newest `python3NN.dll` (Windows, directly under the prefix), `lib/libpython3.*.so*` (Linux) or `lib/libpython3.*.dylib` (macOS) and loads it. Find it with `python -c "import sys; print(sys.base_prefix)"`. |
| `pythonPath` | Sets `PYTHONPATH`. |
| `venvPath` | Sets `CARPO_VENV_PATH`; on start-up the bootstrap prepends the venv's `site-packages` (`Lib/site-packages` on Windows, `lib/pythonX.Y/site-packages` on POSIX) to `sys.path`. |

**venvs:** an embedded interpreter needs the *base* installation's libpython and standard library, so `pythonHome` must point at the **base** install (`sys.base_prefix`), never at the venv (inside a venv `sys.prefix` has neither) — and `venvPath` is what makes the venv's packages importable.

**No Python installed?** Sessions of `kernelType: 'python'` fail to create: `createSession()` rejects with `Kernel process exited before it could register …` and the kernel's stderr (`[carpo] …`) says `No python3NN.dll was found directly under python_home …` / `No libpython3.*.so*/.dylib was found under …`. A Python without its shared library (some Linux/pyenv builds without `--enable-shared`) will not work either.

## Stata

```typescript
await manager.createSession({
    kernelType: 'stata',
    stataHome: 'C:\\Program Files\\StataNow19', // optional: the directory holding Stata's executable
    stataEdition: 'se',                          // optional: when that directory has more than one edition
});
```

Stata sessions need **Stata 17 or newer**, installed and licensed. Callisto does not drive Stata's executable: it loads the shared library Stata ships next to it for its Python integration (pystata), and starts Stata inside the kernel process.

| Option | Effect |
|---|---|
| `stataHome` | Becomes `STATA_HOME` in the kernel (and `SYSDIR_STATA`, which Stata itself reads). When omitted it is `$STATA_HOME`, else the newest directory named `Stata<N>` / `StataNow<N>` under Program Files (Windows), `Stata*` under `/Applications` (macOS) or `stata*` under `/usr/local` (Linux) that has Stata's shared library in it; at the same version StataNow wins. |
| `stataEdition` | Which library to load: `mp-64.dll` / `se-64.dll` / `be-64.dll` (Windows), `libstata-mp.so` / `libstata-se.so` / `libstata.so` (Linux), `Stata<ED>.app/Contents/MacOS/libstata-<ed>.dylib` (macOS). Default: the first of MP, SE, BE present. |

**Ado-files and settings** are Stata's own: `sysdir`, `adopath`, `profile.do` and `net install`ed packages behave as in Stata's own console.

**Stata not usable?** `createSession()` rejects with `Kernel process exited before it could register …`, and the kernel's stderr (`[callisto] …`) says why: `No Stata shared library found in <dir> (Stata 17 or newer is needed)` for a Stata 16 or older (or a wrong directory), `Stata … could not start: Cannot find license file` when it is not licensed.

## Where kernels look for things — summary

| Setting | R | Python | Stata |
|---|---|---|---|
| Installation | `rHome` | `pythonHome` | `stataHome` (+ `stataEdition`) |
| Extra packages | `rLibs` | `venvPath` (+ `pythonPath`) | Stata's `adopath` |
| Shared-library path (POSIX) | `<rHome>/lib` added to `LD_LIBRARY_PATH` / `DYLD_LIBRARY_PATH` by the supervisor before the kernel starts | `<pythonHome>/lib`, likewise | loaded by full path from `stataHome` |
| Working directory | `workingDirectory` | `workingDirectory` | `workingDirectory` |

## Choosing at runtime

A session left without `rHome` / `pythonHome` / `stataHome` uses the first installation Jovian finds. An application that lets people choose — or needs a minimum version — asks Jovian what is there:

```ts
import { listRInstallations, listPythonInstallations, listStataInstallations, findRuntime, readRLibraries } from '@damurka/jovian';

// Every installation, best first: { home, version, label, source, usable, problem?, executable? (Python), editions? / licensed? (Stata) }
const pythons = await listPythonInstallations();

// The one to use: the first that is usable and new enough, else the first found (usable / meetsMinimum say why not)
const r = await findRuntime('r', { minVersion: '4.1.0' });
// A setting's choice is kept even when it is too old or not usable, so the user can be told; undefined if it is not R at all
const chosen = await findRuntime('python', { home: settings.pythonPath, minVersion: '3.10' });

// R's own user and site libraries, to list after a library of your own in rLibs
const libraries = await readRLibraries(r.home);
```

- **`source`** — how it was found: `setting` (findRuntime's `home`), `env` (`R_HOME`, `PYTHONHOME`, `STATA_HOME`), `path`, `registry` (Windows), `launcher` (Windows `py`), `folder` (a usual install location).
- **`usable`** — whether Jovian's kernel can run it. A Python without its shared library (`python3XY.dll`, `libpython3.X.so` / `.dylib`) can't be embedded by the Python kernel; a Stata without `stata.lic` won't start. `problem` says why, for people.
- **Order** — R: `$R_HOME`, `R RHOME`, the registry, the usual folders. Python: `$PYTHONHOME`, the `py` launcher's default (Windows), `python3` / `python` on PATH, pyenv's and conda's, the others the launcher knows. Stata: licensed, then newest.

The search is Themisto's, so a client in any language gets the same answers: from `GET /runtimes/r`, `/runtimes/python` or `/runtimes/stata` of a running supervisor ([Protocol](../protocol.md#get-runtimeswhat)), or without one:

```bash
themisto --find python --min-version=3.10
```

### Installing R packages

`manager.ensureRPackage()` makes sure an R package — and whatever of its dependency tree it needs — is installed. The work is hera's `.jv.pkg.ensure()`, run in a **packages session** of the supervisor's: an R session of its own, never a caller's (which may have the very packages being replaced loaded — on Windows a loaded package's DLL can't be replaced), kept warm between installs and stopped five minutes after the last install gave it back (an install has it for as long as it lasts, a wait for other sessions included). It has no helper R process of its own. A check that finds nothing to do is a function call in that session (milliseconds), not an R start-up; no script file is written. The installing is Themisto's (`native/src/themisto/r_packages.cpp`, `python_packages.cpp`), so a client in any language has it: [`POST /installs/:what`](../protocol.md#post-installswhat). R and pip run with the environment variables the supervisor was started with.

```ts
import { SessionManager, R_PACKAGES_OFFLINE } from '@damurka/jovian';

const manager = new SessionManager();
const result = await manager.ensureRPackage(
    { name: 'myapp', minVersion: '2.0.8', repos: ['https://me.r-universe.dev'], update: false },
    {
        rHome: r.home,
        libraries: [myLibrary, ...await readRLibraries(r.home)], // installed into the first
        minRVersion: '4.1.0',
        onProgress: (p) => console.log(p.phase, p.done, p.total, p.current, p.bytes) // bytes: downloaded so far
    }
);
// { previousVersion, version, installed: [...], offline }
```

Without `update`, nothing is downloaded when `minVersion` is met and the installed tree is consistent, so it is cheap to call before every launch. It installs what is missing or older than any package in the tree requires (read from the installed copies R would load), with `update` also brings the package and its dependencies from `repos` up to date, and with `optional` (default) also the suggested packages of the packages from `repos`, except those named in `onDemandField`. One install runs at a time per library, across processes: a lock file in the library names its holder, which refreshes it while it works; another process takes it over only when the holder's process is gone or the lock went unrefreshed for two minutes, and only its holder removes it; R's own `00LOCK` folders left by a crash are removed; broken downloads are retried; on Linux, CRAN and r-universe binaries are used where they exist, and missing system libraries are named. It rejects with R's explanation, or with an error named `R_PACKAGES_OFFLINE` when the repos can't be reached and what is installed won't do.

The supervisor knows its sessions, whichever client started them, so updates and running sessions don't trip over each other. Before an install that would **replace** packages already installed, it asks the other sessions on the library what they have loaded (`loadedNamespaces()`, asked at that moment; a session running code counts as having anything loaded — on Windows a loaded package's DLL can't be replaced), and `whenInUse` says what happens while any of them has: `'wait'` until they end (the default; progress `waiting`), `'defer'` — reject with an error named `PACKAGES_IN_USE`, installing nothing, its `sessions` the ids, for the caller to try again later (an update in the background, say) — or `'proceed'`. A session started on that library during the install waits for it, and one being started when the install looks counts as using the library; a session whose kernel has ended does not count. The helper R processes that answer for busy sessions are stopped before packages are replaced (they have the sessions' packages attached) and start again when next needed. Installing only missing packages never waits — nothing uses them yet.

### Installing Python packages

Python packages go into a virtual environment of your own (one per application and Python version), with pip, in a process of their own (`python -c`, no script file; pip can't be run inside a running Python, so a warm session would gain nothing):

```ts
import { SessionManager } from '@damurka/jovian';

const python = await findRuntime('python', { minVersion: '3.10' });
const manager = new SessionManager();
await manager.ensurePythonEnvironment(python.executable, venvDir);  // made, or re-made when it came from another Python
const session = await manager.createSession({ kernelType: 'python', pythonHome: python.home, venvPath: venvDir });
const result = await manager.ensurePythonPackages(venvDir, {
    appDir,                                  // its requirements.txt, else pyproject.toml's dependencies
    requirements: ['shiny>=1.0'],
    name: 'mypkg', minVersion: '1.2', update: false
});
// { previousVersion, version, changed, offline }
```

A Python session with `venvPath` has the environment's site-packages first on `sys.path`, and its python as `sys.executable`. As for R, the supervisor knows which of its sessions use the environment: before an install that would **replace** packages already installed (an update, a raised requirement) — pip's own plan (`pip install --dry-run --report`; with a pip older than 22.2, or offline, every unmet requirement already installed counts as replaced) — it waits while they run, defers or proceeds (`whenInUse`, as for R; a Python session doesn't say what it has loaded, so every session on the environment counts; on Windows a loaded compiled module such as numpy's `.pyd` can't be replaced), and a Python session started on the environment during the install waits for it (one being started counts as using it). Installing only missing packages never waits. When no session uses the environment, pip isn't asked first (there is no one to wait for, and the plan costs seconds on the network): new sessions on it wait for the whole install instead. One install runs at a time per environment, across processes. Re-making an environment made from another Python (`manager.ensurePythonEnvironment()`) empties it, so it too waits for the sessions using it, and new ones wait until it is made. The standalone `ensurePythonEnvironment()` and `ensurePythonPackages(venvPython(venvDir), request)` do the same work in a Themisto of their own (`themisto --install`), without any of this.

Nothing is downloaded when every requirement is met (unless `update`), so it is cheap before every launch and works offline once set up. It rejects with pip's explanation, or with an error named `PYTHON_PACKAGES_OFFLINE` when the index can't be reached and what is installed won't do. Python: `$PYTHONHOME`, on Windows the `py` launcher's default, `python3` / `python` on `PATH`, pyenv / conda / macOS frameworks, then every Python the launcher knows (the Store's `python.exe` alias is skipped). Stata: licensed first, then newest, StataNow before Stata.
