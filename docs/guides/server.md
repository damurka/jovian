# Themisto as a server

By default Themisto serves one program on the same machine: it listens on 127.0.0.1, wants the token it gave its parent, and refuses every web page. Nothing in this guide changes that; each part below is something you turn on.

**Whoever gets in can run any code as the user Themisto runs as**, and read and write what that user can. There are no lesser rights. Open it only as far as you need.

## Start it yourself

```bash
JOVIAN_SUPERVISOR_TOKEN=<a long random string> themisto --port 8899 --jupyter --root-dir ~/work
```

It prints one line of JSON when it is ready, with its `url` and `token` (a random one unless you set it).

| Option | Meaning |
|---|---|
| `--host <address>` | Where to listen. Default `127.0.0.1`. For another address, see [From other machines](#from-other-machines). |
| `--port <n>` | Default: a free one. |
| `--base-url <path>` | Every path starts with it (`/lab/`), for a proxy that serves several things. |
| `--jupyter` | Also serve the [Jupyter Server API](#the-jupyter-server-api). |
| `--root-dir <folder>` | The files that API gives access to. Default: the current folder. Implies `--jupyter`. |
| `--notebook [folder]` | Also serve the [notebook page](#the-notebook-page), from the folder it was built to (default: `notebook` beside `themisto`, where the packages have it). Implies `--jupyter`. |
| `--allow-origin <list>` | The web pages that may connect, separated by commas: `https://app.example.com`, `self` (pages of Themisto's own address), `*`. |
| `--apps <path>` | Serve [Shiny apps](hosting.md): a folder of them, or a JSON file. |
| `--max-memory-mb <n>`, `--max-running-seconds <n>`, `--max-sessions <n>` | [Limits](#limits). |
| `--history-dir <folder>`, `--history-days <n>` | Keep what sessions ran [on disk](history.md#on-disk). |
| `--warm-kernels <n>` | Keep that many kernels (at most 32) [started ahead](sessions-lifecycle.md#kernels-kept-warm). |
| `--jupyterhub` | Run as a [JupyterHub](#jupyterhub) user's server. |
| `--replay-buffer-mb <n>` | Output kept for a session while no client is connected (default 64; the oldest is dropped first). |
| `--max-client-buffer-mb <n>` | A client that falls this far behind is disconnected (default 512; 0: never). |
| `--hash-password` | Read a password from stdin, print its hash, and exit. |

An option it does not know, or a number that makes no sense, keeps it from starting.

With any of `--host`, `--port`, `--base-url`, `--jupyter`, `--notebook`, `--root-dir`, `--allow-origin`, `--apps`, `--jupyterhub` or a password, everything is served on **one port**, the WebSockets included.

## Who gets in

- **A token**, `JOVIAN_SUPERVISOR_TOKEN`: `Authorization: Bearer <token>`, Jupyter's `Authorization: token <token>`, or `?token=` in the address (which ends up in logs and browser histories: prefer the header).
- **A password**, for people with a browser. Only its hash is stored:

  ```bash
  themisto --hash-password            # type the password, press Enter
  THEMISTO_PASSWORD_HASH='scrypt$…' themisto --port 8899
  ```

  Themisto then has a login page (`/login`), which takes the token too. A login lasts 12 hours, or until Themisto stops. Ten wrong passwords in a minute from one address, and that address has to wait; behind a proxy, every user has the proxy's address.
- **JupyterHub**, below.

An application of your own does not need the login page: it sends the token. Keep that token on your server, and have your server talk to Themisto, rather than give it to a browser.

In the C++ code, a new way of logging in is one class: `Authenticator` in `native/src/themisto/auth.hpp`.

## Web pages

A browser sends every page's `Origin`, and Themisto refuses the ones that `--allow-origin` does not name. A page on another site has to send the token; the login cookie counts only for pages you named and Themisto's own. With `--jupyter` or `--root-dir`, a request may also give Themisto's own address as its `Origin`, as Python's WebSocket clients do; it needs the token all the same.

## From other machines

Themisto does not do HTTPS. Put a reverse proxy that does in front of it, on the same machine, and leave Themisto on 127.0.0.1:

```
# Caddy
lab.example.com {
    reverse_proxy 127.0.0.1:8899
}
```

The proxy must pass on `Host`, `X-Forwarded-Proto` and WebSockets (Caddy does; nginx needs `proxy_set_header` for `Host`, `X-Forwarded-Proto`, `Upgrade` and `Connection`).

`--host 0.0.0.0` is for networks that are private already (a container's, a VPN). It would send the token, the code and the data unencrypted, so Themisto refuses it unless you add `--insecure-http`, and never accepts it together with `--no-auth` or a token shorter than 16 characters.

## The Jupyter Server API

With `--jupyter`, clients of a Jupyter Server can use Themisto as one: they are given its address and token. Served: `/api`, `/api/status`, `/api/me`, `/api/kernelspecs`, `/api/kernels` with its WebSocket (`/api/kernels/<id>/channels`), `/api/sessions`, `/api/contents` (with one checkpoint per file) and `/files`. A Jupyter kernel id is a session id of Themisto's own API: the two can be used on the same kernel.

Kernels are found by their `kernel.json`, where Jupyter looks for them (`JUPYTER_PATH`, the user's data folder, Python's, the system's). Jovian's own are `jovian-r`, `jovian-python` and `jovian-stata`, offered when R, Python or Stata is installed.

Not there: JupyterLab's pages (Themisto has a small [page of its own](#the-notebook-page)), terminals, server extensions, and the newer `v1.kernel.websocket.jupyter.org` message format, which clients do without.

`/api/contents` and `/files` give access to `--root-dir` and nothing outside it. That is a convenience, not a wall: a kernel can read any file its user can.

## The notebook page

With `--notebook`, Themisto also serves a page to write and run notebooks in a browser: see [The notebook page](notebook.md). In a checkout, `npm run build` puts it beside `themisto`; `npm run build:notebook` builds it alone, to `dist/notebook`, for `--notebook dist/notebook`.

## JupyterHub

Make `themisto --jupyterhub` the command the hub starts for each user:

```python
c.Spawner.cmd = ['/path/to/themisto', '--jupyterhub']
```

Themisto takes its address, its path and its secrets from the environment JupyterHub sets. People log in through the hub, only tokens the hub knows are accepted, and only for users the hub lets into that server. It tells the hub every five minutes when it was last used, a running cell counting as use, so the hub can stop idle servers (`JUPYTERHUB_ACTIVITY_INTERVAL`, in seconds, in `c.Spawner.environment` changes how often). Logging out at the hub logs that browser out of Themisto too.

When the hub stops the server, the kernels are asked to end as in `stop()`; one still running code is ended after about three seconds. Checked with JupyterHub 6.3 on Linux, with its own proxy, its idle culler, named servers, a restart of the hub, a hub that stops answering, HTTPS, a `base_url`, user names with other characters (`zoë`, `o'brien`), and twelve people at once; and on Kubernetes with KubeSpawner 7.2, where pods were deleted, killed, run out of memory and cut off from the hub.

Requires JupyterHub 3 or newer. Not supported: `internal_ssl`, and access given to a group (`access:servers!group=`).

## Stopping it

`POST /shutdown`, or on Linux and macOS a `SIGTERM`, `SIGINT` (Ctrl+C) or `SIGHUP` (systemd's, Docker's and JupyterHub's way), stops every session and then Themisto. If Themisto is killed outright, its kernels end with it. On macOS that holds for Jovian's own kernels, and for other installed ones that know Jupyter's `JPY_PARENT_PID`, as ipykernel does; the rest are left running there. On Linux, programs that a kernel had started may be left.

## Limits

None is set unless you ask. A session may ask for less with `limits` (`{"memoryMb", "runningSeconds"}`), never for more, a restart included.

- **`--max-memory-mb`**: of a kernel and the programs it starts. An R or Python that needs more gets its own out-of-memory error, or ends. Windows and Linux; on macOS there is no such limit, and Themisto does not pretend otherwise. On Linux it holds for each process by itself, not for all together.
- **`--max-running-seconds`**: how long one execution may take, whatever its own `timeout`. It is interrupted then. A kernel that is still at it 10 seconds later is ended, and its clients are told why.
- **`--max-sessions`**: for each user: with JupyterHub by name; everyone who has the token or the password is one user. One more is refused with 429.

Shiny apps have the memory limit too, but they may run for as long as they like and count as no user's sessions.

Without being asked, Themisto also holds back what would bring it down:

- A kernel of Jovian's own that prints faster than its clients can be told waits for them, instead of filling the memory. Other kernels, such as ipykernel, don't wait, and may send hundreds of megabytes as one message: of printed text in one piece larger than 32 MB, the first and the last 16 MB are passed on, with a line between them that says what was left out.
- A session needs about 25 open files. On Linux and macOS, Themisto raises its own limit as far as it may; when there are still too few (`ulimit -n`), one more session is refused and the others go on. So it is when a container allows too few processes.
- JSON nested more than 500 deep, and addresses longer than 4,096 characters, are refused.

## In a container

Themisto can be a container's only command, with no `--init`: `themisto --host 0.0.0.0 --insecure-http --port 8888`, with a token, behind a proxy that does HTTPS. It ends promptly on `docker stop`, and collects the processes that users' code leaves behind. It works as any user, one without a name or a home included, without capabilities, and with a read-only root file system; R needs a `/tmp` it can write to.

**Memory.** When the container runs out, Linux ends a process: one of the kernels, as Themisto sees to. **Kubernetes ends the whole container instead**, with everyone's sessions. Give `--max-memory-mb` a value well below the pod's limit there, and only the code that asked for too much gets an error.

**Health checks.** With `--jupyter` or `--jupyterhub`, `GET /api` (after the base URL: `/user/<name>/api`) answers without a token, with nothing but the version. Without them, check that the port is open.

With KubeSpawner:

```python
c.KubeSpawner.cmd = ['themisto', '--jupyterhub']
c.KubeSpawner.mem_limit = '2G'
c.KubeSpawner.args = ['--max-memory-mb', '1500']
```

## Several clients on one kernel

In every mode, any number of clients can be connected to a session. All of them see the output; a reply, or a question from `readline()`, goes to the one whose code it is. When a client disconnects, its cell goes on, and what the kernel says while nobody is there is kept for the next one. See [Protocol](../protocol.md#several-clients).
