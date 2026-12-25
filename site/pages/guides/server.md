# Themisto as a server

Themisto can serve more than the program that started it: browsers, other computers, Jupyter clients, a whole JupyterHub.

```mermaid
flowchart LR
    prog["Your programs"] -->|token| T["Themisto"]
    page["Web pages"] -->|"password or token"| T
    jup["Jupyter clients"] -->|token| T
    hub["JupyterHub"] -->|"its own login"| T
    T --> r["R"]
    T --> py["Python"]
    T --> st["Stata"]
```

All of this is off until you turn it on.

> [!WARNING]
> **Whoever gets in can run any code as you**, the user that Themisto runs as, and read and write your files. There are no lesser rights. Open it only as far as you need. [Security](security.md) has more.

## Start it yourself

Choose a long random token, and start:

```bash
JOVIAN_SUPERVISOR_TOKEN=<your token> themisto --port 8899
```

It prints a line of JSON with its `url` and `token` when it is ready. Then run some code, from any program that can send HTTP:

```bash
TOKEN=<your token>
curl -H "Authorization: Bearer $TOKEN" -d '{"kernelType":"r"}' http://127.0.0.1:8899/sessions
curl -H "Authorization: Bearer $TOKEN" -d '{"code":"mean(1:10)"}' http://127.0.0.1:8899/sessions/<sessionId>/execute
```

The first answer has the `sessionId` for the second. [Writing a wrapper](writing-a-wrapper.md) goes on from here.

`themisto` is in the npm package for your system: `node_modules/@damurka/jovian-<os>-<cpu>/bin`.

**What do you want to do?**

| | |
|---|---|
| Work in notebooks in the browser | [The notebook page](notebook.md) |
| Serve Shiny apps | [Hosting Shiny apps](hosting.md) |
| Connect from another computer | [From other machines](#from-other-machines) |
| Use it as a Jupyter server, or behind JupyterLab | [As a Jupyter server](jupyter-server.md) |
| Give everyone at a JupyterHub a Themisto | [Under JupyterHub](jupyter-server.md#under-jupyterhub) |
| Run it in Docker or Kubernetes | [In a container](#in-a-container) |

## Who gets in

**Programs** send the token: `Authorization: Bearer <token>`. Keep it on your server, out of web pages. `?token=` in the address works too, but ends up in logs.

**People** with a browser can have a password. Themisto stores only its hash:

```bash
themisto --hash-password                                        # type the password, press Enter
THEMISTO_PASSWORD_HASH='scrypt$…' themisto --port 8899          # with the line it printed
```

There is a login page at `/login` now, which takes the token too. A login lasts 12 hours, or until Themisto stops. After ten wrong passwords in a minute, that address has to wait. Behind a proxy, everyone has the proxy's address.

## Web pages

To let a page of yours connect, name its address:

```bash
themisto --port 8899 --allow-origin https://app.example.com
```

The page has to send the token as well. Separate several addresses with commas. `self` stands for Themisto's own pages.

## From other machines

Themisto doesn't do HTTPS. Leave it on 127.0.0.1, and put a web server that does in front of it. With [Caddy](https://caddyserver.com), this is all:

```text
lab.example.com {
    reverse_proxy 127.0.0.1:8899
}
```

Another proxy must pass on WebSockets, `Host` and `X-Forwarded-Proto`. In nginx, use `proxy_set_header` for those two and for `Upgrade` and `Connection`.

**Without HTTPS**, `--host 0.0.0.0` opens Themisto to a network. Everything is then sent unencrypted, so it insists on `--insecure-http` too. Do this only where the network is private already, as in a container or a VPN. It never works with `--no-auth`, or a token shorter than 16 characters.

## In place of a Jupyter Server

With `--jupyter`, Themisto answers as a Jupyter Server does. With `--jupyterhub`, it is the server of one user of a JupyterHub. See [Run it as a Jupyter server, or under JupyterHub](jupyter-server.md).

## In a container

Themisto can be a container's only command, behind a proxy that does HTTPS:

```bash
themisto --host 0.0.0.0 --insecure-http --port 8888
```

Under JupyterHub on Kubernetes, see [its settings](jupyter-server.md#under-jupyterhub).

- **On Kubernetes, set `--max-memory-mb`** well below the pod's limit, such as 1500 for 2 GB. Otherwise one greedy cell ends the whole pod, with everyone's sessions.
- **Health check:** `GET /api`, after the base URL, answers without a token. It needs `--jupyter` or `--jupyterhub`. Without them, check that the port is open.
- It needs no `--init`, no capabilities and no certain user. The root file system may be read-only, but R needs a `/tmp`.

To start it with the computer and keep it running, see [Running it for real](production.md).

## Limits

There are none until you set them:

```bash
themisto --port 8899 --max-memory-mb 2000 --max-running-seconds 600 --max-sessions 5
```

| Option | Limits | When it is reached |
|---|---|---|
| `--max-memory-mb` | A kernel and what it starts | R or Python gets an out-of-memory error, or ends |
| `--max-running-seconds` | One execution | It is interrupted, and 10 seconds later ended |
| `--max-sessions` | The sessions of one user | One more is refused, with 429 |

- One session can ask for less, with its `limits` option. Never for more.
- The memory limit works on Windows and Linux, not on macOS. On Linux it counts each process by itself.
- Without JupyterHub, everyone counts as one user.
- Shiny apps have the memory limit only.

**Always on**, so that one session can't bring down the rest:

- A kernel that prints faster than its clients read has to wait. ipykernel and other foreign kernels don't, but of a single piece of text over 32 MB only the first and last 16 MB are passed on.
- A session needs about 25 open files. When the system allows no more (`ulimit -n`), new sessions are refused and the others go on.
- JSON nested deeper than 500, and addresses over 4,096 characters, are refused.

## Several clients on one kernel

Any number of clients can use a session together.

- All of them see the output.
- A question from `readline()` goes to the one whose code asks it.
- When a client leaves, its code goes on. What comes out while nobody is there waits for the next one.

[Protocol](../protocol.md#several-clients) has the details.

## Stopping it

Press Ctrl+C, or send `POST /shutdown`. `SIGTERM` and `SIGHUP`, which Docker and systemd use, work too. Every session is stopped first.

If Themisto is killed outright, its kernels end with it. The exception is macOS: an installed kernel that doesn't know Jupyter's `JPY_PARENT_PID` is left running there. On Linux, programs that a kernel had started may be left.

## All options

| Option | |
|---|---|
| `--port <n>` | Default: a free one |
| `--host <address>` | Default: `127.0.0.1`. See [From other machines](#from-other-machines) |
| `--base-url <path>` | Put this before every path, such as `/lab/` |
| `--allow-origin <list>` | [Web pages](#web-pages) that may connect. `*` is all of them |
| `--jupyter` | Answer as a [Jupyter Server](jupyter-server.md) |
| `--root-dir <folder>` | The files it serves. Default: the current folder. Turns on `--jupyter` |
| `--notebook [folder]` | Serve the [notebook page](notebook.md). Turns on `--jupyter` |
| `--jupyterhub` | Run for a [JupyterHub](jupyter-server.md#under-jupyterhub) user |
| `--apps <path>` | Serve [Shiny apps](hosting.md) |
| `--max-memory-mb`, `--max-running-seconds`, `--max-sessions` | [Limits](#limits) |
| `--history-dir <folder>`, `--history-days <n>` | Keep [history on disk](history.md#on-disk) |
| `--warm-kernels <n>` | Start up to 32 kernels [ahead](sessions-lifecycle.md#starting-faster-kernels-kept-warm) |
| `--replay-buffer-mb <n>` | Output kept while no client is there. Default 64, the oldest goes first |
| `--max-client-buffer-mb <n>` | Disconnect a client this far behind. Default 512, 0: never |
| `--hash-password` | Read a password, print its hash, and end |

Themisto doesn't start with an option it doesn't know. All of it, WebSockets included, is served on **one port** when you use any option from `--port` to `--apps`, or a password.

To add a way of logging in, write one C++ class: `Authenticator`, in `native/src/themisto/auth.hpp`.
