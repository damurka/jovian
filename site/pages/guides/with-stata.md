# Working with Stata

Run Stata commands from your program, get tables, graphs and stored results back, and read the dataset.

You need Stata 17 or newer, with a licence, on the computer. Jovian finds it, or you [say where](environments.md#stata).

## Try it

Save this as `auto.mjs`:

```js
import { writeFileSync } from 'node:fs';
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'stata' });
session.on('error', () => {});
session.on('stdout', (text) => process.stdout.write(text));

await session.execute('sysuse auto');

// A stored result
const { userExpressions } = await session.execute('regress price mpg', { userExpressions: { r2: 'e(r2)' } });
console.log('R² is', Number(userExpressions.r2.data['text/plain']));

// A graph
const { output } = await session.execute('scatter price mpg');
const graph = output.find((message) => message.msgType === 'display_data');
writeFileSync('scatter.png', graph.content.data['image/png'], 'base64');

// The data
const page = await session.stata.data({ count: 2, variables: ['make', 'price', 'foreign'], formatted: true });
console.log(page.rows);

await manager.stopAll();
```

It prints the regression, and then:

```text
R² is 0.21958286
[
  [ 'AMC Concord', '4,099', 'Domestic' ],
  [ 'AMC Pacer', '4,749', 'Domestic' ]
]
```

## What shows

| Stata | You get |
|---|---|
| What a command prints | Text on `stdout`. The commands are not repeated |
| `quietly …` | Nothing |
| A graph | `display_data` with `image/png` |
| An error | `error`. `ename` is the return code, such as `r(199)` |

After an error, the rest of the code doesn't run.

## Code of several lines

It works as in a do-file: `///`, comments, loops, `program define`, `mata:`. In one way it is better: a `local` is still there in the next `execute()`.

```js
await session.execute('local controls mpg weight');
await session.execute("regress price `controls'");
```

> [!NOTE]
> Stata's macros start with a backtick, and so do JavaScript's template strings. Put such code in ordinary quotes, as above, or read it from a file.

To run a do-file: `do "analysis.do"`.

## Stored results

`userExpressions` works out any Stata expression after your code. Your `r()` and `e()` stay as they were:

```js
const { userExpressions } = await session.execute('quietly summarize price', {
    userExpressions: { mean: 'r(mean)', n: 'r(N)', command: 'e(cmd)' }
});
```

Each comes as text in `data['text/plain']`: use `Number()`.

## The dataset

`session.stata` reads the data in memory, without printing it:

```js
const { observations, variables, changed } = await session.stata.dataset();
// 74, [{ name: 'make', type: 'str18', format: '%-18s', label: 'Make and model', … }, …], false

const { rows } = await session.stata.data({ start: 1, count: 100 });
```

| `formatted` | A price | `foreign` |
|---|---|---|
| `false` (default) | `4099` | `0` |
| `true` | `'4,099'` | `'Domestic'` |

This is what a data browser in your app needs. Read [a page at a time](data.md#show-it-page-by-page).

## Good to know

- **Errors and results both come on `stdout`.** Stata has no other place.
- **Set no small memory limit.** Drawing a graph starts Java, which takes about 1 GB. With `memoryMb: 400`, the session ends there.
- **Your licence** decides how many may use it at once. Each session is a Stata.
- **These don't work**: `_request()`, `python:` blocks, comms. `listVariables()` is for R and Python: use `stata.dataset()`.

## Next

- [Run code and show its results](running-code.md)
- [Environments](environments.md#stata): choose the edition
- [The kernel behind it](../kernels.md#callisto-stata)
