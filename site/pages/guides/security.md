# Security

R, Python and Stata can do anything that the user who runs them can: read files, delete them, use the network, start programs. **Jovian doesn't change that.** This page says what is protected, what isn't, and what to do about it.

## The one question

**Who writes the code that runs?**

| Who | What to do |
|---|---|
| You, or your user on their own computer | Nothing more. It is like running R yourself |
| You, with values that others type | [Keep values as values](#keep-values-as-values) |
| People you trust, on your server | [HTTPS and a login](#let-people-in), and [limits](#set-limits) |
| Anyone at all | [A container for each of them](#code-from-strangers) |

## What Jovian does

| By default | |
|---|---|
| Themisto listens on this computer only | `127.0.0.1` |
| Every request needs a token | A new random one each time. Your program knows it, and other users of the computer don't |
| Web pages are refused | Until you [allow them](server.md#web-pages) by address |
| Passwords are stored as a hash | And after ten wrong ones in a minute, an address has to wait |

## What Jovian doesn't do

- **No sandbox.** Sessions are separate processes, but run as the same user. One can read the files of another.
- **No lesser rights.** Whoever has the token can run any code.
- **No HTTPS.** Put a web server in front that does it.
- **No limits**, until you set them.

> [!WARNING]
> **The code sees your environment variables.** A session gets those that your program has: database passwords and API keys, too. `Sys.getenv()` shows them all.

Take secrets out before the first session starts:

```js
const password = process.env.DB_PASSWORD;
delete process.env.DB_PASSWORD;

const manager = new SessionManager();
```

Or start the server from an account and a service that has no secrets in the first place.

## Keep values as values

When your page has a box for a title, someone will type code into it. Don't paste text into code. Use `JSON.stringify()` for text, `Number()` for numbers, and a list of allowed names for the rest:

```js
const COLUMNS = ['speed', 'dist'];
if (!COLUMNS.includes(column)) throw new Error('No such column');
const code = `hist(cars[[${JSON.stringify(column)}]], main = ${JSON.stringify(title)})`;
```

## Treat output as foreign

Results can hold HTML with scripts in it.

- Put text on the page with `textContent`, not `innerHTML`.
- Put HTML results in `<iframe sandbox="allow-scripts">`. Leave out `allow-same-origin`, or the frame can reach your page.
- In Electron, keep `contextIsolation` on and `nodeIntegration` off, as they are by default.

## Let people in

1. **Leave Themisto on `127.0.0.1`.** Put a web server with HTTPS [in front of it](server.md#from-other-machines).
2. **Give people the password or your own login, never the token.**
3. **Keep the token on the server.** Not in a page, not in an address, not in a repository.
4. **Run it as a user of its own**, one that owns nothing else.

## Set limits

One runaway loop shouldn't stop everybody:

```js
const manager = new SessionManager({ limits: { memoryMb: 2000, runningSeconds: 600 } });
```

A session can ask for less, never for more. macOS has no limit on memory. [All limits](server.md#limits) are in the server guide.

These keep mistakes small. They don't stop someone who means harm: code can still fill the disk or use the network.

## Code from strangers

Then the wall has to be outside of Jovian. Give each person a container or a virtual machine:

- **a user without rights**, and a read-only file system with a small `/tmp`
- **no network**, or only the addresses that are needed
- **memory, CPU and disk** limited by the container
- **thrown away** after use

[JupyterHub](jupyter-server.md#under-jupyterhub) does this for you: it logs people in and starts a container with a Themisto for each. See [In a container](server.md#in-a-container).

## What is written to disk

| File | When | Has in it |
|---|---|---|
| `~/.jovian/supervisor.json` | With `persistent` | The address and the token. Only you can read it |
| `~/.jovian/supervisor.log` | With `persistent` | What the kernels print as they start |
| The [history](history.md#on-disk) folder | With `history` | All code and output, with every password that was printed |
