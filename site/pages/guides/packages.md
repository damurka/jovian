# Installing packages

Your application can make sure the R or Python packages it needs are there before it starts. Call these before every launch: when everything is in place, nothing is downloaded.

## Installing R packages

```ts
import { SessionManager, findRuntime, readRLibraries } from '@damurka/jovian';

const r = await findRuntime('r', { minVersion: '4.1.0' });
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

What gets installed depends on two settings:

| Setting | Installs |
|---|---|
| neither | What is missing, or older than a package needs |
| `update` | Also the newest version of the package and its dependencies in `repos` |
| `optional` (on by default) | Also what the packages from `repos` suggest, except those named in `onDemandField` |

If it fails, it rejects with R's own explanation. When the repositories can't be reached and what is installed won't do, `error.name` is [`R_PACKAGES_OFFLINE`](../api/settings.md#error-names).

Some things are taken care of for you:

- Broken downloads are tried again, and locks left by a crash are removed.
- Two programs can't install into one library at the same time; the second waits.
- On Linux, ready-made binaries are used where CRAN or r-universe has them, and missing system libraries are named.

## Installing Python packages

Python packages go into a virtual environment of your own, one for each application and Python version:

```ts
import { SessionManager, findRuntime } from '@damurka/jovian';

const python = await findRuntime('python', { minVersion: '3.10' });
const manager = new SessionManager();

await manager.ensurePythonEnvironment(python.executable, venvDir);  // made, or re-made when it came from another Python
const result = await manager.ensurePythonPackages(venvDir, {
    appDir,                                  // its requirements.txt, else pyproject.toml's dependencies
    requirements: ['shiny>=1.0'],
    name: 'mypkg', minVersion: '1.2', update: false
});
// { previousVersion, version, changed, offline }

const session = await manager.createSession({ kernelType: 'python', pythonHome: python.home, venvPath: venvDir });
```

It works offline once everything is there. If it fails, it rejects with pip's explanation; when the index can't be reached and what is installed won't do, `error.name` is [`PYTHON_PACKAGES_OFFLINE`](../api/settings.md#error-names).

`ensurePythonEnvironment()` empties an environment that was made from another Python.

## When a session is using the package

A package that is loaded can't always be replaced, on Windows least of all. So before an install **replaces** a package, Jovian looks at the other sessions that use the same library. `whenInUse` says what to do while one has it in use:

| `whenInUse` | |
|---|---|
| `'wait'` (default) | Wait until those sessions end. The progress says `waiting`. |
| `'defer'` | Install nothing, and reject. `error.name` is [`PACKAGES_IN_USE`](../api/settings.md#error-names). Its `sessions` are their ids, so you can try again later. |
| `'proceed'` | Install anyway. |

- Installing packages that are only **missing** never waits.
- An R session says which packages it has loaded. One that is running code can't, so it counts as using them all.
- A Python session doesn't say, so every session on the environment counts.
- A new session on the same library or environment waits until the install is done.

This covers every session of the same supervisor, whichever program started it. The standalone `ensurePythonEnvironment()` and `ensurePythonPackages(venvPython(venvDir), request)` do the same installing, but know of no sessions.

## Where it happens

R packages are installed from an R session kept for that purpose, never from one of yours. It ends five minutes after the last install. pip runs in a process of its own. Both see the environment variables that the supervisor was started with.

The installing is Themisto's, so a client in any language can ask for it: [`POST /installs/:what`](../protocol.md#post-installswhat).
