# Interrupting running code

Give your app a Stop button. `session.interrupt()` stops the code that is running, as Ctrl-C does in a terminal, and the session keeps its variables.

## Try it

Save this as `stop.mjs`. It starts a minute of sleep, and stops it after a second:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
await session.execute('x <- 42');

setTimeout(() => session.interrupt(), 1000);
const stopped = await session.execute('Sys.sleep(60)', { timeout: 0 });
console.log('finished:', stopped.success);

const after = await session.execute('x');
console.log(after.output[0].content.data['text/plain']);

await manager.stopAll();
```

```text
finished: false
[1] 42
```

The `execute()` that you stopped resolves with `success: false`. It doesn't throw. In Python the error is `KeyboardInterrupt`.

## Did it work?

`interrupt()` tells you, and never throws:

```js
if (!await session.interrupt()) await session.restart();
```

| It returns | |
|---|---|
| `true` | The kernel got it. If nothing was running, nothing happens. |
| `false` | No answer within 5 seconds, or the session is gone. |

## Stop code that takes too long

You need no button for that. Every `execute()` has a `timeout`, 30 seconds unless you say otherwise. When it runs out, Jovian interrupts the code, and `execute()` rejects.

```js
await session.execute(code, { timeout: 5000 });   // at most 5 seconds
await session.execute(code, { timeout: 0 });      // as long as it takes
```

With `interruptOnTimeout: false`, you stop waiting but the code goes on. What you run next waits behind it.

## Limits

| The code is | What happens |
|---|---|
| In a long call into C code | It stops when that call returns |
| Waiting for `input()` or `readline()` | Nothing, until you [answer](interactive-input.md#let-the-user-cancel) |
| Not stopping at all | Use `restart()`, or `stop()` |
| Just finishing | The interrupt may come too late. In Python it can then hit what runs next |

## How it works

A kernel runs code on its main thread, which can't listen meanwhile. So while code runs, a second thread waits for the interrupt and passes it on:

- **R**: it sets the flag that Ctrl-C sets. R looks at it all the time, also in `Sys.sleep()`.
- **Python**: it sends a real `SIGINT`, which also wakes `time.sleep()`.

[Architecture](../architecture/overview.md#inside-a-kernel-process-elara--carpo) has more. In JupyterLab, the Stop button of [Jovian's kernels](jupyter.md) works the same way.
