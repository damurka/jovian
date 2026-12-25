# R code that uses your app's windows

R code can ask your app to do things: open a file at a line, ask "Are you sure?", show a page. Packages written for RStudio do so already, through `rstudioapi`. Your app answers, and they work.

```mermaid
sequenceDiagram
    participant R as R code
    participant A as Your app
    R->>A: showQuestion "Delete all?"
    Note over A: a dialog opens
    A->>R: reply(true)
    R->>A: navigateToFile analysis.R, line 3
    Note over A: the editor opens it
```

## Try it

Save this as `dialogs.mjs`. It needs no R package, and the terminal takes the place of a dialog:

```js
import { createInterface } from 'node:readline/promises';
import { SessionManager } from '@damurka/jovian';

const terminal = createInterface({ input: process.stdin, output: process.stdout });
const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
session.on('stdout', (text) => process.stdout.write(text));

session.on('ui', async ({ method, params, reply }) => {
    if (method === 'pickColour') return reply(await terminal.question(`A colour (now ${params.now})? `));
    if (method === 'progress') return console.log(`${params.done} of ${params.of}`);
    reply?.(null);                                   // answer every question, also those you don't know
});

await session.execute(`
    colour <- .elara.host_ask("pickColour", list(now = "red"), default = "red")
    .elara.host_notify("progress", list(done = 1, of = 1))
    cat("You chose", colour, "\\n")
`, { timeout: 0 });

terminal.close();
await manager.stopAll();
```

```text
A colour (now red)? blue
1 of 1
You chose blue
```

## Two kinds

| From R | In your app | |
|---|---|---|
| `.elara.host_ask(name, params, default)` | There is a `reply` | R **waits** until you call it |
| `.elara.host_notify(name, params)` | No `reply` | R goes on at once |

The names are yours to choose. `params` is a list in R and an object in JavaScript. What you `reply` becomes a value in R.

> [!WARNING]
> **Answer every question**, or R waits forever. `reply?.(null)` at the end of your listener takes care of that. If you have no listener at all, R gets the default at once.

## Make RStudio's functions work

With the R package `rstudioapi` installed, these arrive with names of their own:

| R code | `method` | `params` | Reply |
|---|---|---|---|
| `showQuestion("Delete", "Are you sure?")` | `showQuestion` | `title`, `message`, `ok`, `cancel` | `true` or `false` |
| `showPrompt("Name", "Your name?")` | `showPrompt` | `title`, `message`, `default` | A text |
| `showDialog("Done", "All saved")` | `showDialog` | `title`, `message`, `url` | `null`, when it is closed |
| `askForPassword("Password")` | `askForPassword` | `prompt` | A text |
| `navigateToFile("a.R", 3)` | `navigateToFile` | `file`, `line`, `column` | – |
| `viewer("page.html")` | `viewer` | `url`, `height` | – |

For the first ones in an Electron app, in `main.js`:

```js
import { dialog, shell } from 'electron';

session.on('ui', async ({ method, params, reply }) => {
    if (method === 'showQuestion') {
        const buttons = [params.ok ?? 'OK', params.cancel ?? 'Cancel'];
        const { response } = await dialog.showMessageBox(window, { message: params.title, detail: params.message, buttons, cancelId: 1 });
        return reply(response === 0);
    }
    if (method === 'showDialog') {
        await dialog.showMessageBox(window, { message: params.title, detail: params.message });
        return reply(null);
    }
    if (method === 'navigateToFile') return shell.openPath(params.file);
    reply?.(null);
});
```

`rstudioapi::isAvailable()` is `TRUE` in every session. [All methods](../api/session.md#the-hosts-ui-ui-event) are in the reference.

## Which one do I need?

| R wants to | Use |
|---|---|
| Ask for a line of text, as in a terminal | `readline()`, with [`'input_request'`](interactive-input.md) |
| Use a window of your app | This guide |
| Send your app data to show | [`.elara.display_data()`](with-r.md#show-something-of-your-own) |
| Talk back and forth for a while, both ways | [Comms](comms.md) |
