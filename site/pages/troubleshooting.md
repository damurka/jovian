# Troubleshooting

Find what you see, open it, and do what it says.

> [!TIP]
> A session that doesn't start tells your code very little. The kernel says more. Run your program once like this and read the lines that start with `[elara]` (R), `[carpo]` (Python) or `[callisto]` (Stata):
>
> ```bash
> JOVIAN_LOG_LEVEL=debug node app.js
> ```

## My program

<details>
<summary>It never ends</summary>

Themisto is still running. Call this when you are done:

```js
await manager.stopAll();
```

</details>

<details>
<summary>It crashes with <code>Unhandled 'error' event</code></summary>

An error in R or Python code arrives as Node's `'error'` event, and Node ends the process when nobody listens. Listen, even if you do nothing:

```js
session.on('error', () => {});
```

</details>

<details>
<summary><code>jovian: the kernel binaries were not found</code></summary>

The package for your system is missing. Install again, on this computer, without `--omit=optional` or `--no-optional`:

```bash
npm install @damurka/jovian
```

In a source checkout, run `npm run build` first.

</details>

<details>
<summary><code>jovian: there are no prebuilt kernels for …</code></summary>

There is no ready-made package for your system. [Build Jovian from source](building.md#using-your-own-build), then set `JOVIAN_NATIVE_DIR` to `dist/native/Release`.

</details>

<details>
<summary><code>version 'GLIBC_2.xx' not found</code></summary>

Your Linux is older than Ubuntu 24.04, which the packages are made for. Update it, or [build from source](building.md).

</details>

<details>
<summary><code>Assertion failed: !(handle->flags & UV_HANDLE_CLOSING)</code> as my program ends</summary>

This is [a fault in Node on Windows](https://github.com/nodejs/node/issues/56645), when `process.exit()` comes right after network activity. Nothing is lost. Let the program end by itself, or wait a moment before `process.exit()`.

</details>

## Starting a session

<details>
<summary><code>Kernel process exited before it could register</code></summary>

The kernel ended as it started. Its own reason is at the end of the message, after `Kernel output:`. Look for that text here.

</details>

<details>
<summary><code>Did not receive kernel configuration within 60s</code></summary>

The kernel is running, but stuck. A very slow disk or a virus scanner can do this. Run with `JOVIAN_LOG_LEVEL=debug` to see how far it got.

</details>

<details>
<summary><code>workingDirectory does not exist or is not a directory</code></summary>

Make the folder first, or correct the path. Jovian doesn't make it for you.

</details>

<details>
<summary><code>no kernel executable is configured for kernelType …</code></summary>

The kernel for that language is not beside `themisto`: `elara` for R, `carpo` for Python, `callisto` for Stata. Install Jovian again, or build it again if you use your own build. The other languages still work.

</details>

<details>
<summary><code>Supervisor process exited before it was ready</code></summary>

Themisto refused to start. The line with `[themisto] FATAL:` says why: a port that is in use, or [options](guides/server.md) that would leave it open to anyone.

</details>

<details>
<summary><code>WebSocket connection to session … failed</code> or <code>closed before it was ready</code></summary>

Themisto has most likely ended. Look for its last lines with `JOVIAN_LOG_LEVEL=debug`, and make a new `SessionManager`.

</details>

<details>
<summary><code>cannot bind tcp://127.0.0.1: … Address in use</code></summary>

Another program took the port in between. Start the kernel again, and it gets new ones. Only kernels started by Jupyter, or with `kernelType: 'jupyter'`, can have this.

</details>

<details>
<summary><code>kernelType 'ark' needs arkPath</code></summary>

Install Positron, or say where Ark is, with `arkPath` or `ARK_PATH`.

</details>

## R

<details>
<summary><code>R_HOME is not set</code> or <code>Could not load R.dll</code></summary>

Jovian didn't find R. Ask R where it is, and pass that as `rHome`:

```bash
R RHOME
```

On Windows, if `R.dll` is not in `<rHome>\bin\x64`, pass its folder as `rPath`.

</details>

<details>
<summary><code>Could not load … libR.so</code></summary>

This R has no shared library. Use R from CRAN or from your Linux distribution, or build it with `--enable-R-shlib`.

</details>

<details>
<summary>No <code>libR.dylib</code> on macOS</summary>

`rHome` must be the framework's `Resources` folder. `R RHOME` prints it.

</details>

<details>
<summary><code>there is no package called …</code></summary>

The package is not in this R's libraries. Give its library as `rLibs`, or [install it](guides/packages.md).

</details>

<details>
<summary><code>failed to lock directory … Try removing … 00LOCK</code></summary>

An earlier install was cut off and left a lock. Delete the folder `00LOCK-<package>` in that library, then install again.

</details>

<details>
<summary><code>the kernel's R code (hera) could not be loaded</code></summary>

Did you change `packages/hera`? Then the error is in your change; R's message follows the colon. Otherwise it is a fault in Jovian: please [report it](https://github.com/damurka/jovian/issues).

</details>

## Python

<details>
<summary><code>No libpython3 … was found</code> or <code>No python3NN.dll was found</code></summary>

`pythonHome` is not a Python that Jovian can load. Ask Python for the right folder:

```bash
python -c "import sys; print(sys.base_prefix)"
```

If that is what you passed, this Python has no shared library, as with some pyenv builds. Install another one, or build it with `--enable-shared`.

</details>

<details>
<summary>My virtual environment's packages can't be imported</summary>

Pass the environment as `venvPath`, and the Python it was **made from** as `pythonHome`. The environment itself can't be `pythonHome`.

</details>

<details>
<summary><code>Could not load …</code>, though the file is there</summary>

The library is 32-bit, or something it needs is missing. Use a 64-bit Python.

</details>

## Stata

<details>
<summary><code>No Stata shared library found</code></summary>

You need Stata 17 or newer. If you have it, pass the folder with its program as `stataHome`.

</details>

<details>
<summary><code>Cannot find license file</code></summary>

Stata is installed but not licensed. Start Stata itself once, and enter the licence.

</details>

## Running code

<details>
<summary><code>Execution timed out after 30000ms</code></summary>

The code took longer than its `timeout`, and Jovian stopped it. The session is ready for more. Give the code more time, or `0` for no limit:

```js
await session.execute(code, { timeout: 0 });
```

</details>

<details>
<summary><code>complete()</code>, <code>inspect()</code> or <code>kernelInfo()</code> time out</summary>

The kernel is running code, and answers when that ends. Pass `waitForCell: false` to hear at once that it is busy. If the code was left running by mistake, call `session.interrupt()`.

</details>

<details>
<summary><code>execute()</code> never resolves while a Shiny app runs</summary>

`shiny::runApp()` keeps the session until the app ends. Start the app with `createShiny()` instead, and stop it with `interrupt()`.

</details>

<details>
<summary><code>This execution didn't allow interactive input</code></summary>

The code asked a question. Allow that with `{ allowStdin: true }`, and answer the `'input_request'` event: see [Interactive input](guides/interactive-input.md).

</details>

<details>
<summary><code>Queue cleared</code></summary>

The session was stopped, restarted or crashed before your code had its turn. Run it again in a session that works.

</details>

<details>
<summary><code>Execution queue is full</code></summary>

A hundred calls are waiting already, from all clients of the session together. Wait for some to end, or raise `queueSize`.

</details>

<details>
<summary><code>Session … was stopped; createSession() starts a new one</code></summary>

Your code still uses a session after `stop()`, `stopAll()` or `detach()`. `session.isStopped` tells you before you ask.

</details>

<details>
<summary><code>Execution aborted: an earlier execution failed with stopOnError</code></summary>

This is what `stopOnError` is for: earlier code failed, so this was skipped. `result.aborted` is `true`.

</details>

<details>
<summary><code>interrupt()</code> does nothing, or returns <code>false</code></summary>

- **Waiting for `input()`**: answer it first.
- **In a long call into C code**: it stops when that call returns. If it doesn't, use `restart()`.
- **Idle**: there is nothing to stop.

See [what can't be interrupted](guides/interrupting.md#limits).

</details>

<details>
<summary>Comm messages get lost</summary>

Listen for `'comm'` before you run the code that opens the comm, and register the target in R first. Comms work in R sessions only: see [Comms](guides/comms.md).

</details>

<details>
<summary><code>Waiting for … sessions using … to end before replacing it</code></summary>

Those sessions have the package loaded. End or restart them, or pass `whenInUse: 'defer'` to be told instead of waiting: see [Installing packages](guides/packages.md#when-a-session-is-using-the-package).

</details>

## Crashes

<details>
<summary><code>kernel process exited unexpectedly</code></summary>

The kernel crashed, most often in a package's compiled code. Bring the session back, under the same id but without its variables:

```js
await session.restart();
```

`STATUS_ACCESS_VIOLATION` and other codes in the message say how it ended.

</details>

<details>
<summary><code>heartbeat gave up waiting for a response</code></summary>

The kernel is running but has not answered for a minute. It is stuck, not busy: a busy kernel still answers. `restart()` it.

</details>

<details>
<summary><code>The session's kernel has ended</code></summary>

The kernel crashed earlier, and you sent it more code. `restart()` the session, or make a new one.

</details>

<details>
<summary><code>WebSocket connection to the supervisor closed unexpectedly</code></summary>

Themisto itself has ended, and its sessions with it. Make a new `SessionManager`.

</details>

<details>
<summary><code>Cannot restart session …: it was already stopped</code></summary>

`stop()` is for good. Create a new session.

</details>

<details>
<summary><code>elara</code> or <code>carpo</code> is still running after I killed Node</summary>

They end with Themisto, and Themisto ends with the Node program that started it. With `persistent` it stays on purpose, until it has been idle for `idleShutdownMinutes`. To end it now, end the `themisto` process.

</details>

## Calling Themisto yourself

<details>
<summary><code>401 missing or wrong access token</code>, or close code 4401</summary>

Send the token: `Authorization: Bearer <token>`, or `?token=` for a WebSocket. See [Access](protocol.md#access).

</details>

<details>
<summary><code>403 requests from web pages are not accepted</code>, or close code 4403</summary>

Browsers are refused unless you allow the page, with [`--allow-origin`](guides/server.md#web-pages).

</details>

## Still stuck?

If a build fails, see [Building from source](building.md#if-the-build-fails). For anything else, [open an issue](https://github.com/damurka/jovian/issues) with the message, your system, and what the kernel printed with `JOVIAN_LOG_LEVEL=debug`.
