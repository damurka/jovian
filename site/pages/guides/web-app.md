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

## 1. Write the two files

The server is `server.js`, and the page is `index.html` beside it. Choose a step to see its lines. The server needs no web framework; in Express or Fastify, the parts stay the same.

:::walkthrough
@file server.js
<!-- code: ../../../examples/web-app/server.js -->
@file index.html
<!-- code: ../../../examples/web-app/index.html -->
@step Set the limits {server.js: `const MAX_VISITORS` to `const visitors`}
How many may come, how long an unused R stays, and how much memory and time each may take. With `warmKernels: 1` an R is started ahead, so most visitors don't wait for it.
@step Give each browser its own R {server.js: `function sessionOf` to `}`}
It keeps the promise, not the session. Two quick requests of one visitor then wait for the same R, and don't start two.
@step Start it, and notice when it ends {server.js: `async function start` to `}`}
When an R ends or crashes, the visitor is forgotten. The next request starts a new one.
@step Build the code yourself {server.js: `const COLUMNS` to `}`}
**The visitor never sends code.** They send a column, a number and a title, and the server checks them. The title goes in with `JSON.stringify()`, so it stays a title whatever is typed. [More on that](running-code.md#put-values-into-code).
@step Send each result at once {server.js: `async function run` to `}`}
Each message from R becomes a line of JSON. A WebSocket works as well, and is better when the page also sends things while code runs.
@step Know the browser again {server.js: `const server` to `});`}
A cookie that nobody can guess says whose R it is.
@step Stop what nobody uses {server.js: `setInterval` to `}, 60_000)`}
Once a minute, an R that has waited too long is stopped, and its memory is free.
@step End with the server {server.js: `for (const signal` to `}`}
`stopAll()` ends every R before the server goes.
@step Send the choice {index.html: `    $('form')` to `    });`}
The page reads the answer line by line while it comes. The last piece may be half a line, so it waits for the rest.
@step Show text as text {index.html: `    function addText` to `    }`}
What the visitor typed can be in the output. It never becomes HTML.
@step Show the plot {index.html: `    function show` to `    }`}
A picture comes in base64, with the width it is to be shown in.
:::

## 2. Run it

```sh
npm init -y
npm pkg set type=module
npm install @damurka/jovian
node server.js
```

Open `http://127.0.0.1:3000/` and press **Run**. The steps appear one by one, then the histogram. Press **Stop** in the middle, and it stops. Open the page in another browser: that is another R.

## One R for each, or one for all

The example gives every browser a session of its own. That isn't always best:

| Choose | When |
|---|---|
| One session for each visitor | They have data or steps of their own |
| One session for all | Everyone asks the same quick questions. They wait for each other |
| A new session for each request | Nothing may be left over. Slower: use `warmKernels` |

## If visitors may write code

Then they can do all that your server's user can: read its files, use its network, and see its environment variables. Jovian doesn't fence them in. Read [Security](security.md) before you allow it.

## Before others can reach it

The example listens on `127.0.0.1` only: this computer. To let others in, you need HTTPS, a login and a service that starts it again. [Running it for real](production.md) has the steps.

## Next

- [Run code and show its results](running-code.md): every kind of output
- [Variables and tables](data.md): show large tables page by page
- [Long jobs](jobs.md): for what takes longer than a visitor waits
