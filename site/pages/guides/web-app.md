# Build a web app

A page where visitors choose what to see, R calculates it on your server, and the result appears while it is being made. Every visitor has an R of their own.

```mermaid
flowchart LR
    a["Ada's browser"] --> S["Your server, with Jovian"]
    b["Ben's browser"] --> S
    S --> r1["Ada's R"]
    S --> r2["Ben's R"]
```

> [!TIP]
> Is your page a Shiny app already? Then you need no program: see [Hosting Shiny apps](hosting.md).

## 1. The server

Save this as `server.js`. It needs no web framework; in Express or Fastify, the parts stay the same.

<!-- code: ../../../examples/web-app/server.js -->

## 2. The page

Save this as `index.html`, beside it:

<!-- code: ../../../examples/web-app/index.html -->

## 3. Run it

```sh
npm init -y
npm pkg set type=module
npm install @damurka/jovian
node server.js
```

Open `http://127.0.0.1:3000/` and press **Run**. The steps appear one by one, then the histogram. Press **Stop** in the middle, and it stops. Open the page in another browser: that is another R.

## How it works

**The visitor never sends code.** They send a column, a number and a title. The server checks these and builds the code itself. A title goes in with `JSON.stringify()`, so it stays a title whatever is typed. [More on that](running-code.md#put-values-into-code).

**One session for each browser**, found by a cookie that nobody can guess.

| Choose | When |
|---|---|
| One session for each visitor | They have data or steps of their own |
| One session for all | Everyone asks the same quick questions. They wait for each other |
| A new session for each request | Nothing may be left over. Slower: use `warmKernels` |

**The answer is a stream.** Each message from R becomes a line of JSON, sent at once. A WebSocket works as well, and is better when the page also sends things while code runs.

**There is an end to everything:**

| Limit | In the example |
|---|---|
| Visitors at once | `MAX_VISITORS` |
| An R that nobody uses | Stops after `IDLE_MINUTES` |
| Memory of one R | `limits.memoryMb` |
| Time for one request | `limits.runningSeconds`, and `timeout` |

**`warmKernels: 1`** keeps one R started ahead, so most visitors don't wait for it.

## If visitors may write code

Then they can do all that your server's user can: read its files, use its network, and see its environment variables. Jovian doesn't fence them in. Read [Security](security.md) before you allow it.

## Before others can reach it

The example listens on `127.0.0.1` only: this computer. To let others in, you need HTTPS, a login and a service that starts it again. [Running it for real](production.md) has the steps.

## Next

- [Run code and show its results](running-code.md): every kind of output
- [Variables and tables](data.md): show large tables page by page
- [Long jobs](jobs.md): for what takes longer than a visitor waits
