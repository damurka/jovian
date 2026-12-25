# Your first session

In a few minutes you go from an empty folder to R and Python answering your own program.

You need Node.js 22.13 or newer, and R or Python. [Install](install.md) has the details.

## 1. Make a project

```sh
mkdir try-jovian
cd try-jovian
npm init -y
npm install @damurka/jovian
```

## 2. Run some R

Save this as `hello.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});                              // always listen for errors
session.on('stdout', (text) => process.stdout.write(text)); // what R prints

await session.execute('x <- c(4, 8, 15, 16, 23, 42)');
await session.execute('cat("The mean is", mean(x), "\\n")');

await manager.stopAll();                                    // always end with this
```

Run it:

```sh
node hello.mjs
```

```text
The mean is 18
```

The second line of code knew `x` from the first. That is what a session is: one running R that remembers.

> [!NOTE]
> Two lines belong in every program. Without the `'error'` listener, an error in R code ends your program. Without `stopAll()`, your program never ends.

## 3. Get a plot

`execute()` gives you everything the code produced. A plot is a PNG image in base64. Save this as `plot.mjs` and run it:

```js
import { writeFileSync } from 'node:fs';
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

const result = await session.execute('plot(cars)');
const plot = result.output.find((message) => message.msgType === 'display_data');
writeFileSync('cars.png', plot.content.data['image/png'], 'base64');

await manager.stopAll();
```

Open `cars.png`: there is your plot. (Python's plots don't come this way yet: see [Working with Python](guides/with-python.md#show-a-figure).)

## 4. Now Python

Only `kernelType` changes. Save this as `python.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'python' });
session.on('error', () => {});

const result = await session.execute('sum(range(1, 11))');
console.log(result.output[0].content.data['text/plain']);

await manager.stopAll();
```

```text
55
```

Only the last value of the code comes back like this. For more, use `print()`.

You can have R and Python sessions side by side in one program. Each is a process of its own.

## 5. When the code is wrong

An error in the code doesn't throw. Look at `success`. Save this as `wrong.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

const result = await session.execute('log("a")');
if (!result.success) console.log(result.error.message);

const next = await session.execute('1 + 1');            // the session goes on
console.log(next.output[0].content.data['text/plain']);

await manager.stopAll();
```

```text
non-numeric argument to mathematical function
[1] 2
```

## What you have now

| | |
|---|---|
| `SessionManager` | One in your program. It starts sessions, and ends them all |
| `Session` | One running R or Python, with its variables |
| `execute()` | Runs code. Its result has everything that came of it |
| Events, such as `'stdout'` | The same, while the code still runs |

Code may take 30 seconds. For more, pass a time in milliseconds, or `0` for no limit: `session.execute(code, { timeout: 0 })`.

## What next?

| You want to | Read |
|---|---|
| Show text, plots, tables and errors on the screen | [Run code and show its results](guides/running-code.md) |
| Build a whole app | [A desktop app](guides/electron.md), [a web app](guides/web-app.md), [a console](guides/console.md) |
| Know what is special about your language | [R](guides/with-r.md), [Python](guides/with-python.md), [Stata](guides/with-stata.md) |
| Use a certain R or Python, or a virtual environment | [R, Python and Stata environments](guides/environments.md) |
| Restart a session, or survive a crash | [Session lifecycle](guides/sessions-lifecycle.md) |
| Add a Stop button | [Interrupting](guides/interrupting.md) |
| Answer `readline()` and `input()` | [Interactive input](guides/interactive-input.md) |
| Write code in the browser, without a program of your own | [The notebook page](guides/notebook.md) |
| Look up a method | [`Session`](api/session.md) |

Something doesn't start? See [Troubleshooting](troubleshooting.md).
