# Build a console or an editor

People who type code expect help: names completed with Tab, `?mean`, a second line when a bracket is open, Ctrl+C. The kernel knows all of that. You ask, and show the answer.

| Your user | You call |
|---|---|
| Presses Enter | `isComplete()`: run it, or wait for another line? |
| Presses Tab, or types | `complete()` |
| Asks for help, or points at a name | `inspect()` |
| Presses Ctrl+C, or Stop | `interrupt()` |
| Answers a question of the code | `sendInputReply()` |

## The whole program

A console for your terminal, for all three languages. Save it as `console.mjs`:

<!-- code: ../../../examples/interactive/console.js -->

```sh
node console.mjs python
```

```text
python 3.12.10
> def double(x):
+     return x * 2
+
> double(21)
42
```

Type `r`, `python` or `stata` after the name. Ctrl+D ends it.

## Is the code complete?

```js
await session.isComplete('mean(c(1,');
// { status: 'incomplete', indent: '' }
```

| `status` | Do |
|---|---|
| `complete` | Run it |
| `incomplete` | Ask for another line |
| `invalid` | Run it: the error tells the user what is wrong |
| `unknown` | Run it |

Let an empty line run the code in any case, so that nobody gets stuck.

## Complete names

```js
const { matches, cursor_start, cursor_end } = await session.complete('x <- mea', 8);
```

Replace the code from `cursor_start` to `cursor_end` with the match that was chosen. The second argument is where the cursor is.

**As the user types**, pass `waitForCell: false`. Then a kernel that is busy answers at once, with nothing, and your editor never hangs:

```js
await session.complete(code, cursor, { waitForCell: false });
```

R completes even while code runs: [a second R](../kernels.md#completion-inspection-is_complete) helps out.

## In CodeMirror

Give this to `autocompletion({ override: [source] })`:

```js
async function source(context) {
    const code = context.state.doc.toString();
    const { matches, cursor_start, cursor_end } =
        await session.complete(code, context.pos, { waitForCell: false });
    if (context.aborted || matches.length === 0) return null;
    return { from: cursor_start, to: cursor_end, options: matches.map((label) => ({ label })) };
}
```

In a web page or an Electron window, `session` is on the other side: send the code there and get the answer back, as in [the desktop app](electron.md) and [the web app](web-app.md).

> [!NOTE]
> Positions count characters as people do. An emoji is one. In JavaScript's strings it is two. If your code can have emoji in it, count with `[...text].length`.

## Show help

```js
const { found, data } = await session.inspect('mean');
if (found) show(data['text/html'] ?? data['text/plain']);
```

| Language | You get |
|---|---|
| R | The help page, as text and as HTML |
| Python | The signature and the docstring |
| Stata | A variable described and summarized, or where a command is |

R can also open its help pages in a browser: `await session.r.helpUrl('mean')` gives the address.

## Next

- [Variables and tables](data.md): the pane next to the console
- [Interactive input](interactive-input.md): more on questions
- [Interrupting](interrupting.md): what can't be stopped
