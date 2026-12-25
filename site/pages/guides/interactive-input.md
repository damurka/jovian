# Interactive input

Some code stops to ask a question: `input()` in Python, `readline()` in R. Jovian hands you the question, you ask your user, and the code goes on with the answer.

```mermaid
sequenceDiagram
    participant K as R or Python
    participant J as Jovian
    participant Y as Your app
    K->>J: input("name? ")
    J->>Y: 'input_request' event
    Note over Y: you ask your user
    Y->>J: sendInputReply("Ada")
    J->>K: "Ada"
```

## Answer a question

Two things are needed: a listener that answers, and `allowStdin: true` on the call. Save this as `ask.mjs`:

```js
import { createInterface } from 'node:readline/promises';
import { SessionManager } from '@damurka/jovian';

const terminal = createInterface({ input: process.stdin, output: process.stdout });
const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'python' });
session.on('error', () => {});
session.on('stdout', (text) => process.stdout.write(text));

session.on('input_request', async ({ prompt }) => {
    session.sendInputReply(await terminal.question(prompt));
});

await session.execute('name = input("Your name? ")\nprint("Hello,", name)', { allowStdin: true });

terminal.close();
await manager.stopAll();
```

```text
Your name? Ada
Hello, Ada
```

In an app with windows, show a dialog in that listener instead. Answer whenever you have the answer.

## Several questions

Each one is an event of its own, and the next comes after you answer. To answer from a list:

```js
const answers = ['5', '7'];
session.on('input_request', () => session.sendInputReply(answers.shift()));
```

## Let the user cancel

The code waits for as long as it takes: the `timeout` of `execute()` stops counting at a question. So give your dialog a Cancel button.

`interrupt()` has no effect while the code waits for an answer. To cancel, do one of these:

- answer with an empty text, then call `interrupt()`;
- call `session.restart()`, which loses the variables.

## If you leave out `allowStdin`

The code gets an error instead of waiting forever:

| | |
|---|---|
| Python | `RuntimeError`, and `execute()` resolves with `success: false` |
| R | A message on stderr, and `readline()` reads nothing |

The message starts with `This execution didn't allow interactive input`.

R code can also ask through [a window of your app](dialogs.md).

## Good to know

- On Windows, `readline()` needs R 4.2 or newer.
- `password` in the event tells you to hide what is typed.
