# Comms

A **comm** is an open line between your app and code in R. Either side can send at any time, so a slider in your window can drive a variable in R. Jupyter widgets are built on comms.

Comms work in **R sessions only** for now.

```mermaid
sequenceDiagram
    participant A as Your app
    participant K as Code in R
    A->>K: open "echo"
    A->>K: { text: "hi" }
    K->>A: { echo: "hi" }
    Note over A,K: either side, at any time
    A->>K: close
```

## Talk to R

First, R says what it answers to: a *target*. Then your app opens a comm to it. Save this as `echo.mjs`:

```js
import { once } from 'node:events';
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

await session.execute(`
.elara.CommManager$register_comm_target("echo", function(comm, message) {
    comm$on_message(function(msg) {
        comm$send(list(echo = msg$content$data$text))
    })
})
`);

const comm = await session.openComm('echo');
const answer = once(comm, 'message');
await comm.send({ text: 'hi' });
console.log((await answer)[0]);

await comm.close();
await manager.stopAll();
```

```text
{ echo: 'hi' }
```

If there is no such target, the comm emits `'close'` right away.

## Let R start

R can open the comm too. It arrives in your app as a `'comm'` event. Listen **before** you run the code:

```js
session.on('comm', (comm, data) => {
    console.log(comm.targetName, 'says', data);
    comm.on('message', (message) => console.log('R says', message));
    comm.send({ text: 'hello, R' });
});

await session.execute(`
.elara.CommManager$register_comm_target("from_r", function(comm, message) NULL)
comm <- .elara.CommManager$new_comm("from_r")
comm$on_message(function(msg) comm$send(list(echo = msg$content$data$text)))
comm$open(list(greeting = "from R"))
`);
```

Register the target first. Without it, `new_comm()` returns `NULL`.

## In R

| On `comm` | Does |
|---|---|
| `comm$send(data)` | Sends a message to your app |
| `comm$on_message(handler)` | Runs `handler` for each message from it |
| `comm$on_close(handler)` | Runs `handler` when the app closes the comm |
| `comm$close()` | Closes the comm |

What you sent is in `message$content$data`, and binary data in `message$buffers`. An error in a handler is logged, and the session goes on.

## In your app

| On `comm` | |
|---|---|
| `send(data)` | Sends a message. Rejects if the comm is closed |
| `close(data?)` | Closes it |
| `'message'` event | R sent something |
| `'close'` event | R closed it, or the session ended: `data.reason` says which |
| `id`, `targetName`, `closed` | |

`session.commInfo()` lists the open comms.

## Good to know

- While R runs code, messages wait for it to finish.
- A `restart()` closes every comm. Open them again on `'restarted'`.
- To handle the raw messages yourself, use `commOpen()`, `commMsg()` and `commClose()`: see [`Session`](../api/session.md#comms).
