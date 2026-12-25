# Running it for real

Your program works on your computer. This is what changes when others depend on it.

## The short list

| | |
|---|---|
| ☐ | R or Python, and every package, are installed on the server |
| ☐ | A user of its own runs it, one without secrets |
| ☐ | It starts with the computer, and again after a crash |
| ☐ | HTTPS and a login are in front of it |
| ☐ | Memory, time and the number of sessions have limits |
| ☐ | Sessions that nobody uses are stopped |
| ☐ | A session that dies is replaced |
| ☐ | You hear about errors |

## What the server needs

| | |
|---|---|
| **System** | Ubuntu 24.04 or as new, Windows, or macOS 14: [the list](../install.md#where-it-runs) |
| **Node.js** | 22.13 or newer, if your program uses the library |
| **R, Python or Stata** | With the packages. Jovian brings none |
| **Memory** | About 90 MB for each R that has just started. Add what your data needs, times the sessions |

Measure your own: `listSessions()` gives `memoryBytes` for each, when it does what your users do.

**Install packages before you start**, not in the first request. [Installing packages](packages.md) does it and is quick when nothing is missing.

## Start it with the computer

On Linux, give systemd a file like this, `/etc/systemd/system/cars.service`:

```ini
[Unit]
Description=The cars app
After=network.target

[Service]
User=cars
WorkingDirectory=/srv/cars
ExecStart=/usr/bin/node server.js
Environment=PORT=3000
Restart=always
TimeoutStopSec=30

[Install]
WantedBy=multi-user.target
```

```sh
sudo systemctl enable --now cars
journalctl -u cars -f                # what it prints
```

- **`User=cars`** is an account that owns nothing but this. The code that runs can do what this user can.
- **`Restart=always`** brings your program back. Its sessions start empty, so keep nothing in them that you can't make again.
- **`TimeoutStopSec`** leaves time for `stopAll()`.

For [Themisto by itself](server.md), without a program of yours, only one line is different:

```ini
ExecStart=/opt/jovian/themisto --port 8899 --max-memory-mb 2000 --max-sessions 20
EnvironmentFile=/etc/jovian.env
```

Put `JOVIAN_SUPERVISOR_TOKEN=…` in `/etc/jovian.env`, and let only root read that file.

## End well

Stop the sessions when the system asks your program to end:

```js
for (const signal of ['SIGINT', 'SIGTERM']) {
    process.once(signal, async () => {
        setTimeout(() => { manager.killAll(); process.exit(1); }, 10_000).unref();
        await manager.stopAll();
        process.exit();
    });
}
```

If it never gets that far, nothing is left running anyway: Themisto ends with your program.

## Put HTTPS in front

Leave your program on `127.0.0.1`. With [Caddy](https://caddyserver.com), this is the whole configuration, certificate included:

```text
cars.example.com {
    reverse_proxy 127.0.0.1:3000
}
```

If you use nginx, turn off `proxy_buffering` for a page that shows output as it comes. Otherwise it all arrives at the end.

## Set limits

```js
const manager = new SessionManager({
    limits: { memoryMb: 2000, runningSeconds: 600 },
    warmKernels: 2
});
```

Count sessions yourself, as [the web app](web-app.md) does, and stop those that nobody has used for a while. [Limits](server.md#limits) has the details, and what they can't do.

## When a session dies

It will happen: a package crashes, or memory runs out. Replace it, and say so:

```js
session.on('exit', async ({ reason }) => {
    logger.warn({ reason }, 'R ended');
    await session.restart();
});
```

If it dies again at once, stop trying after a few times.

## Hear about it

Send Jovian's messages to where yours go:

```js
const manager = new SessionManager({
    logger: (level, message, data) => {
        if (level === 'error' || level === 'warn') myLogger[level](message, data);
    }
});
```

And ask now and then how things are:

```js
for (const { sessionId, status, memoryBytes } of await manager.listSessions()) {
    metrics.gauge('r_memory', memoryBytes, { sessionId, status });
}
```

To check a session from end to end, run something small: `await session.execute('1', { silent: true, timeout: 5000 })`. For Themisto by itself, use [`GET /api`](server.md#in-a-container).

## More than one server

A session lives on the computer where it was started. So with several servers behind a load balancer, **a visitor must always reach the same one**: turn on "sticky sessions". For a fresh container for each user, look at [JupyterHub on Kubernetes](jupyter-server.md#under-jupyterhub).

## Update

1. Read the [changelog](../../../CHANGELOG.md).
2. `npm install @damurka/jovian@latest`, on the server. The kernels come with it.
3. Restart your service. With `persistent`, the old Themisto goes on until its sessions end: call `stopAll()` once.

Updating R itself can need its packages again, as R keeps them for each version.

## Next

- [Security](security.md)
- [Themisto as a server](server.md)
- [Troubleshooting](../troubleshooting.md)
