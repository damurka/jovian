# Run code and show its results

You send code. Back come text, values, tables, plots and errors. This guide shows how to get each of them and put it on the screen.

```mermaid
flowchart LR
    code["Your code"] --> kernel["R, Python or Stata"]
    kernel -->|"while it runs"| events["events: 'stdout', 'message' …"]
    kernel -->|"when it is done"| result["result.output"]
    events --> screen["Your screen"]
    result --> screen
```

## Two ways to get results

**All at once**, when the code is done. Good for reports and tests:

```js
const result = await session.execute('x <- 1:10; mean(x)');
console.log(result.output);
```

**As they come**, while the code runs. Good for anything that a person watches:

```js
session.on('stdout', (text) => process.stdout.write(text));
session.on('message', ({ msgType, content }) => show(msgType, content));
await session.execute(code);
```

Both give the same messages, in the same order. Use one of them for the screen, or everything shows twice.

## What comes back

Each message has a `msgType` and a `content`:

| `msgType` | What it is | Where to look |
|---|---|---|
| `stream` | Printed text | `content.text`, and `content.name`: `stdout` or `stderr` |
| `execute_result` | The value of the last line | `content.data` |
| `display_data` | A plot, a widget, something shown on purpose | `content.data` |
| `error` | An error in the code | `content.ename`, `content.evalue`, `content.traceback` |
| `clear_output` | "Remove what I showed so far" | `content.wait`: only when the next output comes |

> [!NOTE]
> **Only the last value shows.** The code `1` and `2` on two lines gives you `2`, in R and in Python. To see more, print: `print(summary(x))`.

`data` holds the same thing in one or more forms. Take the best one that you can show:

| Key | Value | Comes from |
|---|---|---|
| `text/plain` | Text | Everything |
| `image/png` | The picture in base64 | Plots in R, graphs in Stata |
| `image/svg+xml` | SVG as text | Plots in R, [if you ask for it](with-r.md#plots) |
| `text/html` | HTML as text | R widgets, `View()`, `.elara.display()` |

## Show all of it in a page

This program runs three pieces of R and writes a web page with what came of them. The function `toHtml` is the part to take with you. Save it as `report.mjs`:

<!-- code: ../../../examples/basic/results-to-html.js -->

```sh
node report.mjs
```

Open `report.html`. It shows a summary, a plot and an error.

Four things in it are easy to get wrong:

- **Escape text** before it goes into a page. Output can have `<` in it.
- **HTML goes into a sandboxed frame.** It can hold scripts, and they come from whoever wrote the code.
- **Plots have twice the pixels** they are shown with, so that they are sharp. The size to show is in `content.metadata['image/png'].width`.
- **Tracebacks from R have colours in them**, meant for a terminal. Take them out, or use a library that turns them into HTML.

## Get a value, not text

To go on calculating in JavaScript, don't read numbers out of printed text. Ask for a value by name:

```js
const { userExpressions } = await session.execute('m <- mean(cars$speed)', {
    userExpressions: { mean: 'm' }
});
console.log(userExpressions.mean.data['text/plain']);      // [1] 15.4
```

For more than one number:

:::tabs
@tab R
Have the code write JSON, and read what it printed:

```js
const result = await session.execute('cat(jsonlite::toJSON(list(mean = mean(cars$speed), n = nrow(cars)), auto_unbox = TRUE))');
const text = result.output
    .filter((message) => message.msgType === 'stream' && message.content.name === 'stdout')
    .map((message) => message.content.text)
    .join('');                                             // it can come in several pieces
const { mean, n } = JSON.parse(text);                      // 15.4 and 50
```

This needs the R package jsonlite.
@tab Python
Have the code write JSON, and read what it printed:

```js
const result = await session.execute('import json\nx = [4, 8, 15]\nprint(json.dumps({"mean": sum(x) / len(x), "n": len(x)}))');
const text = result.output
    .filter((message) => message.msgType === 'stream' && message.content.name === 'stdout')
    .map((message) => message.content.text)
    .join('');                                             // it can come in several pieces
const { mean, n } = JSON.parse(text);                      // 9 and 3
```
@tab Stata
Ask for each by its name, and make a number of its text:

```js
const { userExpressions } = await session.execute('sysuse auto, clear\nregress mpg weight', {
    userExpressions: { r2: 'e(r2)', n: 'e(N)' }
});
const r2 = Number(userExpressions.r2.data['text/plain']);  // 0.65…
```
:::

For whole tables, there is a [better way](data.md).

## Put values into code

What your user typed must arrive as a value, never as code. `JSON.stringify()` makes a string that R and Python read correctly:

```js
const title = 'He said "hi"';
await session.execute(`plot(cars, main = ${JSON.stringify(title)})`);
```

- Check numbers with `Number.isFinite()`.
- For names of columns, compare with a list that you know.
- For a lot of data, write a file and let the code read it.

> [!WARNING]
> Without this, someone can type `"); unlink("~", recursive = TRUE)` as a title. See [Security](security.md).

In Stata, `` ` `` and `$` have a meaning inside a string, too. Allow only letters, digits and spaces there.

## Errors

An error in the code doesn't throw:

```js
const result = await session.execute('log("a")');
if (!result.success) console.log(result.error.message);    // non-numeric argument to mathematical function
```

What came before the error is in `result.output` as always. Its last message has the details:

| | `ename` | `evalue` |
|---|---|---|
| R | `ERROR` | `non-numeric argument to mathematical function` |
| Python | `ZeroDivisionError` | `division by zero` |
| Stata | `r(199)` | `command foo is unrecognized` |

R's warnings are not errors. They are text on `stderr`.

`execute()` does throw when the code couldn't run to its end: it took more than 30 seconds, or the session died. See [all the reasons](../api/README.md#errors-and-timeouts).

## Show progress

Print as you go, and the text arrives as you go. To replace a line in place of adding one, clear first:

```r
for (i in 1:5) {
    .elara.clear_output(wait = TRUE)
    cat("Step", i, "of 5\n")
    Sys.sleep(1)
}
```

On `clear_output`, empty your output area. With `wait: true`, do it when the next message arrives, so that nothing flickers.

## Next

- [A console](console.md): completion, help and code of several lines
- [A desktop app](electron.md) and [a web app](web-app.md): this guide inside a whole program
- [Long jobs](jobs.md): code that runs for hours
