# Your first session

In a few minutes you go from an empty folder to R, Python or Stata answering your own program.

You need Node.js 22.13 or newer, and one of the three languages. [Install](install.md) has the details.

:::steps
### Make a project

```sh
mkdir try-jovian
cd try-jovian
npm init -y
npm install @damurka/jovian
```

### Run some code

Save this as `hello.mjs`:

:::tabs
@tab R
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
// Always listen for errors
session.on('error', () => {});
// What R prints
session.on('stdout', (text) => process.stdout.write(text));

await session.execute('x <- c(4, 8, 15, 16, 23, 42)');
await session.execute('cat("The mean is", mean(x), "\\n")');

// Always end with this
await manager.stopAll();
```

It prints:

```text
The mean is 18
```
@tab Python
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'python' });
// Always listen for errors
session.on('error', () => {});
// What Python prints
session.on('stdout', (text) => process.stdout.write(text));

await session.execute('x = [4, 8, 15, 16, 23, 42]');
await session.execute('print("The mean is", sum(x) / len(x))');

// Always end with this
await manager.stopAll();
```

It prints:

```text
The mean is 18.0
```
@tab Stata
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'stata' });
// Always listen for errors
session.on('error', () => {});
// What Stata prints
session.on('stdout', (text) => process.stdout.write(text));

await session.execute('scalar x = (4 + 8 + 15 + 16 + 23 + 42) / 6');
await session.execute('display "The mean is " x');

// Always end with this
await manager.stopAll();
```

It prints:

```text
The mean is 18
```
:::

Run it:

```sh
node hello.mjs
```

The second line of code knew `x` from the first. That is what a session is: one running R, Python or Stata that remembers.

> [!NOTE]
> Two lines belong in every program. Without the `'error'` listener, an error in the code ends your program. Without `stopAll()`, your program never ends.

### Get what the code made

`execute()` gives you everything the code produced, not only its text. Save this as `result.mjs` and run it:

:::tabs
@tab R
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

A plot is a PNG image in base64. Open `cars.png`: there it is.
@tab Python
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'python' });
session.on('error', () => {});

const result = await session.execute('sum(range(1, 11))');
console.log(result.output[0].content.data['text/plain']);     // 55

await manager.stopAll();
```

Only the last value of the code comes back like this. For more, use `print()`. Plots don't come this way yet: see [Show a figure](guides/with-python.md#show-a-figure).
@tab Stata
```js
import { writeFileSync } from 'node:fs';
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'stata' });
session.on('error', () => {});

const result = await session.execute('sysuse auto, clear\nscatter mpg weight');
const plot = result.output.find((message) => message.msgType === 'display_data');
writeFileSync('auto.png', plot.content.data['image/png'], 'base64');

await manager.stopAll();
```

A graph is a PNG image in base64. Open `auto.png`: there it is.
:::

### See what happens when the code is wrong

An error in the code doesn't throw. Look at `success`. Save this as `wrong.mjs` and run it:

:::tabs
@tab R
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});

const result = await session.execute('log("a")');
if (!result.success) console.log(result.error.message);

// The session goes on
const next = await session.execute('1 + 1');
console.log(next.output[0].content.data['text/plain']);

await manager.stopAll();
```

It prints:

```text
non-numeric argument to mathematical function
[1] 2
```
@tab Python
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'python' });
session.on('error', () => {});

const result = await session.execute('1 / 0');
if (!result.success) console.log(result.error.message);

// The session goes on
const next = await session.execute('1 + 1');
console.log(next.output[0].content.data['text/plain']);

await manager.stopAll();
```

It prints:

```text
division by zero
2
```
@tab Stata
```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'stata' });
session.on('error', () => {});

const result = await session.execute('foo');
if (!result.success) console.log(result.error.message);

// The session goes on
const next = await session.execute('display 1 + 1');
console.log(next.output[0].content.text);

await manager.stopAll();
```

It prints:

```text
command foo is unrecognized
2
```
:::
:::

You can have sessions of several languages side by side in one program. Each is a process of its own.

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
