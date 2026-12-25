# Long jobs

Some code runs for minutes or hours. Hand it over with `submit()`: nobody has to wait for it, and it goes on when your program ends.

| | `execute()` | `submit()` |
|---|---|---|
| Returns | When the code is done | At once, with a `Job` |
| Time limit | 30 seconds, unless you change it | None |
| Your program ends | The code is stopped | With `persistent`, it goes on |
| For | What someone waits for | What someone comes back to |

## Start it in one program, collect it in another

Save this as `start.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager({ persistent: true });
const session = await manager.createSession({ kernelType: 'r' });

await session.submit(`
    for (i in 1:5) { cat("Step", i, "\\n"); Sys.sleep(1) }
    "done"
`, { id: 'fit' });

console.log('Started in session', session.info.sessionId);
await manager.detach();                        // leave, and let it run
```

And this as `collect.mjs`:

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager({ persistent: true });
const session = await manager.attachSession(process.argv[2]);
session.on('error', () => {});
const job = session.job('fit');

const now = await job.status();
console.log(now.status, now.output.map((part) => part.text ?? '').join(''));

const { status, output } = await job.wait();
console.log(status, output.at(-1).data['text/plain']);

await manager.stopAll();
```

Run the first. Within five seconds, run the second with the id that it printed:

```sh
node start.mjs
node collect.mjs <the id>
```

```text
running Step 1
Step 2

ok [1] "done"
```

The first program was gone already. The job wasn't.

## Follow a job

```js
const { status, output, started } = await job.status();     // now
const done = await job.wait();                              // when it has ended
const maybe = await job.wait({ timeout: 5000 });            // at most 5 seconds: look at its status
```

| `status` | |
|---|---|
| `queued` | It waits for the code before it |
| `running` | `output` has what it put out so far |
| `ok`, `error` | It has ended by itself |
| `cancelled` | You stopped it |
| `timeout` | It took longer than the `timeout` you gave |
| `failed` | The session died or was restarted. `error` says why |
| `aborted` | Code before it failed, with `stopOnError` |

`wait()` doesn't throw when the code fails. Look at `status`.

## Stop a job

```js
await job.cancel();
```

One that runs is interrupted. One that waits is taken out of the queue.

## Show a list of jobs

```js
for (const { id, status, created } of await session.jobs()) {
    console.log(id, status, new Date(created).toLocaleTimeString());
}
```

The 200 newest that have ended are kept, for as long as the session lives. To keep more, save what `wait()` gives you, or turn on [history on disk](history.md#on-disk).

## Good to know

- **One session does one thing at a time.** Jobs wait for each other, and for `execute()`. For jobs side by side, use a session for each.
- **`id` is yours to choose**, and must be new. Without one, you get one in `job.id`.
- **`output` is that of a notebook file**, so it is not quite like that of `execute()`: look for `output_type`, not `msgType`. Of a very long output, the oldest part is dropped, and `truncated` is `true`.
- **A session that nobody is connected to** stops after an hour, but [not while it runs code](sessions-lifecycle.md#finding-a-session-again).
- **Save results in the code**, with `saveRDS()` or to a file. Variables are gone when the computer restarts.

## Next

- [Finding a session again](sessions-lifecycle.md#finding-a-session-again)
- [Limits](server.md#limits) on time and memory
- [`submit()` in the reference](../api/session.md#submitcode-options-promisejob)
