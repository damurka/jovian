# Variables and tables

Show what is in the session, as the Environment pane of RStudio does, and open tables of any size.

## Try it

Save this as `variables.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
await session.execute('mycars <- cars; x <- 1:3; fit <- lm(dist ~ speed, mycars)');

console.table(await session.listVariables());

const page = await session.readTable('mycars', { start: 1, count: 3 });
console.log(page.columns.map(({ name }) => name), page.rows, 'of', page.rowCount);

await manager.stopAll();
```

```text
┌─────────┬──────────┬──────────┬──────────────────────────┬───────┬──────────────┐
│ (index) │ name     │ size     │ summary                  │ table │ type         │
├─────────┼──────────┼──────────┼──────────────────────────┼───────┼──────────────┤
│ 0       │ 'fit'    │ '12'     │ 'List of 12'             │ false │ 'lm'         │
│ 1       │ 'mycars' │ '50 × 2' │ '50 obs. of 2 variables' │ true  │ 'data.frame' │
│ 2       │ 'x'      │ '3'      │ '1 2 3'                  │ false │ 'integer'    │
└─────────┴──────────┴──────────┴──────────────────────────┴───────┴──────────────┘
[ 'speed', 'dist' ] [ [ '4', '2' ], [ '4', '10' ], [ '7', '4' ] ] of 50
```

Everything is text, ready to show. `table: true` means that `readTable()` can open it.

## Keep a pane up to date

Ask again each time code has ended:

```js
async function run(code) {
    const result = await session.execute(code);
    session.listVariables().then(showPane, () => {});      // the session may have ended meanwhile
    return result;
}
```

> [!WARNING]
> Don't ask from a listener for `'status'`. The question itself makes the session busy and then idle, so you would go on asking forever.

## Show it page by page

A table can have millions of rows. Read only those on the screen:

```js
const SIZE = 100;
async function showPage(number) {
    const { columns, rows, rowCount } = await session.readTable('mycars', { start: number * SIZE + 1, count: SIZE });
    drawTable(columns, rows);
    drawPager(number, Math.ceil(rowCount / SIZE));
}
```

Rows count from 1. One call gives at most 100,000.

**To sort or filter**, let R or Python do it, and read the result:

```js
await session.execute('.view <- mycars[order(-mycars$dist), ]', { silent: true });
const page = await session.readTable('.view', { count: 100 });
```

`readTable()` takes the name of a variable, not code. A dataset in a package, such as `cars`, must be copied into a variable first.

## What counts as a table

| Language | |
|---|---|
| R | Data frames, tibbles, data.tables, matrices |
| Python | pandas DataFrames and Series, NumPy arrays |
| Stata | The dataset: use [`session.stata`](with-stata.md#the-dataset) |

A Python list of lists isn't one. Make it a DataFrame.

## Good to know

- Both calls **wait for running code**. Show the old list meanwhile.
- `listVariables()` gives at most 5000. Names that start with a dot (R) or `_` (Python) are left out, and so are Python's modules.
- To get numbers for calculating, not for showing, use [JSON](running-code.md#get-a-value-not-text) or a file.

## Next

- [All fields](../api/session.md#variables-and-tables-r-python) in the reference
- [R's `View()` in your app](dialogs.md)
