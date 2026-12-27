# Changelog

What each release of `@damurka/jovian` (and its platform packages, released together) changed for someone using it.
Versions come from tags ([how](https://jovian.damurka.com/contributing/releasing)); the newest is first.

## 0.3.1 (27 December 2026)

- **A packaged Electron app finds its kernels** in `app.asar.unpacked`; `JOVIAN_NATIVE_DIR` need not be set for it any more. If your packager left them inside `app.asar`, the error says what to change. It was `spawn … ENOENT`.
- **A session that was stopped says so.** `execute()`, `complete()` and the like reject at once after `stop()`, `stopAll()` or `detach()`. They used to wait for ever, or until their timeout.
- **`listVariables()` and `readTable()` answer** when a cell before them fails with `stopOnError`, or in a notebook. They used to fail with "Execution aborted" or "var_list failed: no reply". Code that waits is still skipped.

## 0.3.0 (24 December 2026)

- **The documentation is a site**, <https://jovian.damurka.com/>, with search and a reference of everything the package exports. "Getting started" begins with `npm install`, and "Troubleshooting" finds the fix for an error you paste. The package no longer has a copy of the docs in it.
- **Several clients can share a kernel.** All see its output, and a reply goes to whoever asked. Output while nobody is connected is kept, up to 64 MB, for the next client. A restart or stop by one is told to the others: `Session` emits `'restarted'` or `'exit'`.
- **Kernels by name:** `createSession({ kernelName: 'python3' })` starts any installed Jupyter kernel; the supervisor finds and reads its `kernel.json`. Elara is optional: the supervisor starts without it.
- **Themisto finds R, Python and Stata itself.** A client in any language can leave out `rHome` and the like, or ask what is installed: `GET /runtimes/r`, or `themisto --find r`. `listRInstallations()`, `findRuntime()` and the others now ask Themisto, so its program has to be there.
- **The supervisor does what the library did**, so a client in any language has it: the queue with timeouts and interrupts, history, variables, tables, Stata's data and `session.r`'s calls. It also starts Shiny apps, installs packages, and answers completion and help while R is busy. See the [protocol](https://jovian.damurka.com/reference/themisto-and-kernels/protocol) and [writing a wrapper](https://jovian.damurka.com/guides/other-languages/wrapper). In JavaScript, every function is called as before. What differs:
  - An install waits for every session of the supervisor that uses the packages, also one that another process started, not only for the manager's own.
  - R and pip run with the environment variables the supervisor was started with, not the ones `process.env` has at the time of the install.
  - `ensurePythonEnvironment()` and `ensurePythonPackages()` by themselves now need Themisto's executable.
  - `Session.request('complete_request')` and `'inspect_request'` get the helper's answer too while R is busy.
  - A session's clients share one queue, so `queueSize` counts what all of them wait for.
  - A `timeout` counts from when the kernel starts on the code, not from when it was sent to the kernel.
  - What a client had queued still runs when it goes away (`detach()`, or its process ends); it used to be lost.
  - `getHistory()` also has what other clients ran, and after `attachSession()` what ran before. Its limit is 500 000 bytes of stream messages for each execution, not characters.
  - `stopAll()` asks the supervisor to shut down, and kills it only if that takes more than 5 seconds.
  - A persistent supervisor left running by an older version is replaced once it has no sessions; until then, what only a newer one can do fails and says so.
- A Python installation in a folder itself named `python` (`/opt/python`) is recognised when it is `$PYTHONHOME` or chosen.
- **Themisto can be a server** ([guide](https://jovian.damurka.com/guides/servers-and-hosting/server)), when asked to: everything on one port, for browsers (`--allow-origin`), people (a login page, with a password or the token) and other machines (behind an HTTPS proxy). The default is as locked down as before.
- **The Jupyter Server API** (`--jupyter`): kernels, sessions, files, for clients of a Jupyter Server.
- **A notebook page** (`--notebook`, [guide](https://jovian.damurka.com/get-started/notebook)), opens, edits, runs and saves notebooks in a browser, with completion, help and input. It has menus, a list of all commands, an outline, the variables and their tables, undo for changes to the cells, find and replace, folding, export as a script or a web page, printing, and a view for phones; it saves by itself. Its start page shows what is running, and uploads, renames, copies, downloads, deletes and edits files. It is in the platform packages, and works on a Jupyter Server too.
- `last_modified` in the Jupyter Server API is the same every time it is asked for, for a file that nobody writes. It could differ by a microsecond, and clients then took the file for changed by someone else.
- **Hosting Shiny apps** (`--apps`, [guide](https://jovian.damurka.com/guides/servers-and-hosting/hosting)). Themisto serves a folder of apps to visitors, with its login or without. It starts an app at the first visit, adds R processes for a busy one if allowed, and stops it when nobody is left. One that ends under its visitors is started again.
- **Code over plain HTTP, and background jobs:** `POST /sessions/:id/execute` answers with all that came of it, or line by line; `POST /sessions/:id/jobs`, `session.submit()` in JavaScript, runs it with nobody waiting ([Protocol](https://jovian.damurka.com/reference/themisto-and-kernels/protocol#post-sessionsidexecute-and-jobs)).
- **Limits** on a session's memory and on how long an execution may run, and on the sessions of a user (`limits`, `--max-memory-mb`, `--max-running-seconds`, `--max-sessions`). None by default.
- **Kernels kept warm** (`warmKernels`, `--warm-kernels`): a session like an earlier one is there at once, its first cell included. Off by default.
- **History on disk** (`history`, `--history-dir`), for sessions that are gone: `manager.savedHistories()`. Off by default.
- **The list of variables is remembered** until something runs, so asking again costs the kernel nothing.
- **JupyterHub** (`--jupyterhub`): Themisto as a hub user's server, with the hub's login.
- **An installed kernel (`kernelName`, `kernelType: 'jupyter'`) that asks for input in its first cells is heard.** About one new session in four could wait for ever at `readline()` or `input()`. A session is now ready once the kernel can reach it, up to 30 seconds, instead of half a second after it was started.
- An installed kernel that ends while it starts is tried again on other ports, up to twice. If it still ends, creating the session fails and says why. It used to give a session with a dead kernel.
- With many sessions starting at once, one could stay without an answer from its kernel, and then not be stopped: looking for a free port could cut another session's connection for good. It no longer can, and nothing waits for ever on a connection that is lost.
- A client that is gone or stuck, and never answers when its session ends, no longer keeps memory and threads of the supervisor's for minutes.
- A request whose JSON has a field of the wrong type is answered with 400 and the reason, not an empty 500.
- **Themisto and its kernels withstand more.** Each of these used to end or block one of them:
  - JSON nested very deep, in a request or a file; an address of many thousand characters (some systems); a named pipe in the served folder.
  - Output faster than anyone reads it: it filled the memory. The kernel now waits.
  - An installed kernel (ipykernel) that prints very fast sends all of it in one message, of hundreds of megabytes, and does not wait. Of text sent in one piece larger than 32 MB, the first and the last 16 MB are passed on, with a line between them that says how much was left out.
  - More sessions than there may be open files or processes: one more is refused, and the others go on. Themisto also raises its own limit of open files.
  - R: text or names that are not valid UTF-8; `options(prompt = )` and `options(echo = FALSE)`; code that asks for input where there is none, such as `menu()`. A `print()` of the user's own broke the list of variables. After a native crash, R asked what to do for ever.
  - On Linux and macOS, `parallel::mclapply()` with output, `multiprocessing` and `os.fork()`: what children print is now part of the cell. A child that ended while the kernel was waiting for its next cell could end the kernel.
  - Python: text with lone surrogates.
  - On Linux and macOS, a kernel is no longer in Themisto's process group or at its terminal. `kill 0` in a cell ended the server, and `getpass.getpass()` stopped it.
- A Python error is told from your own code on; it used to begin with two lines from inside the kernel (`__carpo_run`).
- Python's `getpass.getpass()` asks the client, as `input()` does, with `password: true`.
- **In containers**, Themisto started by its name alone finds its kernels, needs no `--init`, and is not the one Linux ends when memory runs out ([guide](https://jovian.damurka.com/guides/servers-and-hosting/server#in-a-container)).
- `GET /api` of the Jupyter Server API needs no token, as Jupyter's own does not: for health checks.
- A kernel that ends while it starts is reported with what it said. A file that can't be written is answered with 403 or 507 and the reason, not always 500.
- What `GET /history/:id` reads from disk has all of a cell as soon as the cell is reported as over.
- `themisto` refuses options it does not know and numbers out of range; it used to ignore the first, and to crash or go on with the second.
- **On Linux and macOS, stopping Themisto with a signal** (Ctrl+C, `kill`, systemd, Docker, JupyterHub) stops its kernels first, properly; they used to be left running. They also end when Themisto is killed, as they do on Windows.
- **Nothing is left behind when the program that uses the library is killed** (Linux and macOS; it was so on Windows): the supervisor notices, and ends with its kernels, unless it is `persistent`. For programs in other languages: `themisto --end-with-stdin`.
- **On Linux and macOS, kernels and installs no longer inherit the supervisor's sockets:** a connection it closed could stay open, its client waiting, for as long as a kernel started since was running.
- The supervisor tries another port when the one it chose for its WebSockets is taken in the meantime; it used to fail to start.
- On Linux and macOS, starting an R session no longer changes the supervisor's own `PATH`, which could crash it when another request read the environment at that moment.
- A supervisor told to stop when idle (`persistent`) no longer stops while a kernel is at work.
- A restarting session stays listed, instead of being gone for a moment.
- **Stopping a session takes about 30 ms instead of 115:** the supervisor notices at once that the kernel has ended, and its heartbeat no longer sleeps through being told to stop.
- **`createShiny()` returns about 100 ms sooner** (about 160 ms, now 55, with shiny loaded): the supervisor sees at once whether the app takes connections yet.
- On Windows, `process.exit()` right after `stop()` or `stopAll()` no longer aborts with `Assertion failed: !(handle->flags & UV_HANDLE_CLOSING)`. That was a fault of Node's that `fetch()` could set off. The library no longer uses it.
- **An `execute()` the supervisor cannot send rejects at once**, with the reason: the session is gone (`session not found`), or an option has the wrong type (`invalid execute frame: …`). It used to wait out its timeout, or forever with `timeout: 0`, holding up every cell queued behind it.

## 0.2.11 (6 October 2026)

- **`session.r` and `session.stata`** have what only that kernel can do, such as `r.listPackages()`, `r.createShiny()` and `stata.dataset()`. They are `undefined` for other kernels. The old names on `Session`, such as `session.listPackages()`, are gone.
- **A kernel's registration is verified and matched to its launch.** The supervisor takes a registration only when its signature checks and it is the launch's own (`--registration-id`); any other is refused and that kernel ends. Nothing on the machine can name a session's ports but its kernel.
- **Large replies arrive 2 to 8 times sooner.** The supervisor no longer compresses messages on the same machine: a 4 MB page took 740 ms, now 190. Stata's answers are put together at once: 2,000 variables took 185 ms, now 22.
- **Large messages pass through the supervisor untouched.** From 64 KB, a message goes on as the kernel sent it. It used to be parsed and written again. A 10 MB write took 200 ms, now 125.
- **A session is ready when its output is heard:** the supervisor waits for the kernel's `iopub_welcome` instead of 50 ms, so the first cell's output cannot be published before it listens.
- **Stopping and ending.** A kernel's last output is passed on. A process it left behind (R's `system()`) no longer holds up its end. A kernel that is ending on its own gets up to 12 s, and one that is stuck 2 s, as before.
- **The next cell waits for the interrupt** of a timed-out one, so it can't be hit by it. `createShiny()` tries another port when its own was taken. `detach()` stops the manager's own packages and helper sessions. Two processes that start a persistent supervisor at once share one.
- Nothing a kernel publishes is dropped on its way out: the first messages of a request handled right after the session became ready could be (the kernel's internal PUB/SUB hop, now PUSH/PULL).
- The R debugger no longer writes to freed memory when a request timed out while R was stopped at a breakpoint.
- hera has tests of its own (`npm run test:hera`), run in CI on every platform and R version.
- The npm packages carry `THIRD_PARTY_NOTICES.md` (Adrastea began as a fork of QuantStack's xeus and xeus-zmq) and this changelog; the workspace declares Node >= 22.13; CI builds its native dependencies once.

## 0.2.10 (4 October 2026)

- **Sessions always start.** The kernels and the supervisor take their ports and report them, instead of looking for free ones first. On a busy machine, about one session in 400 had a channel that never answered. A kernel started from a connection file takes exactly those ports, or exits with `cannot bind`.
- **Installs can't be cut off or doubled.** The packages session stays for as long as an install lasts. The library's lock is taken over only when its holder is gone. A session being started counts as using its library. Helper R processes are stopped before packages are replaced.
- **A kernel that ended is known as ended:** `isStopped` is true, `execute()` rejects at once, and installs no longer wait for it.
- `loadedRPackages()` answers at once and never interrupts a running cell.
- The playground has a Packages tab; a guide for running the kernels from JupyterLab, `jupyter console` and `jupyter_client` ([Jovian and Jupyter](https://jovian.damurka.com/guides/servers-and-hosting/jupyter)).
- CI is not repeated on the merge into `main`.

## 0.2.9 (4 October 2026)

- Hovering a keyword says what it is: R's reserved words show their help page; Python's show the language reference. Python's `inspect` reads the whole name under the cursor.

## 0.2.8 (4 October 2026)

- **Any installed Jupyter kernel runs under Themisto:** `kernelType: 'jupyter'` with `listJupyterKernels()`.
- **R packages install in a packages session** of the manager's (hera's `.jv.pkg.ensure()`), not in a script run by `Rscript`; updates wait only for the sessions that have what they replace loaded, or defer (`whenInUse`); Python installs coordinate with sessions the same way.
- `main` is protected: changes come by pull request once CI passed; releases stay tags.

## 0.2.7 (3 October 2026)

- `ensureRPackage()`, `ensurePythonPackages()` and `ensurePythonEnvironment()`: DataSuite's package installers, in Jovian.
- `findRuntime()` picks the R, Python or Stata to use; installations say how they were found and whether the kernel can run them.

## 0.2.6 (3 October 2026)

- hera, the R kernel's own R code, is built into Elara and loaded as `tools:jovian` with every name dot-named, as Ark lays out its R code; nothing is installed into R. The library and kernels must be from the same release from here on.
- `stop_on_error` aborts what is queued behind a failure before its reply goes out.
- A Stata error inside a loop is reported once, without the loop's echo.

## 0.2.5 (2 October 2026)

- Every R and Python installation on the machine is found, and the lists are exported (`listRInstallations()`, `listPythonInstallations()`, `listStataInstallations()`).

Earlier versions are described by their releases on GitHub.
