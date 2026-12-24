# History

A session remembers what it ran and what came of it. Use that to show a transcript again after a reload, or to keep a record on disk.

## Show what was run

```js
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();
const session = await manager.createSession({ kernelType: 'r' });
session.on('error', () => {});
await session.execute('x <- 1:10');
await session.execute('mean(x)');

for (const entry of session.getHistory()) {
    console.log(`[${entry.executionCount}] ${entry.code}`);
    for (const message of entry.messages) {
        if (message.msgType === 'execute_result') console.log(message.content.data['text/plain']);
    }
}

await manager.stopAll();
```

```text
[1] x <- 1:10
[2] mean(x)
[1] 5.5
```

`getHistory()` returns at once. Each entry has the `code` and all its `messages`: text, results, plots and errors. It also has what other clients of the session ran, and it survives a `restart()`.

**What is kept**

- The latest 200 executions.
- Of the text that one prints, the newest 500 000 bytes or so. `entry.truncated` tells you when some is missing.
- Not what you ran with `silent: true`.

The list is live. Copy it if you need it as it is now.

## On disk

Normally the history goes when the session does. Give a folder to keep it:

```js
const manager = new SessionManager({ history: { folder: 'history', days: 30 } });
```

Read it back at any time, also from another program:

```js
for (const { sessionId, lastUsed } of await manager.savedHistories()) {
    const entries = await manager.savedHistory(sessionId);    // as getHistory() gives them
    console.log(sessionId, entries.length, 'executions');
}
```

Each session has one file, `<session id>.jsonl`. It is removed `days` after it was last written: 30, unless you say otherwise. For a Themisto that you start yourself, the options are `--history-dir` and `--history-days`.

> [!WARNING]
> Code and output are written as they are, **with any password that was printed**. On Linux and macOS only you can read the files. On Windows they have the permissions of the folder.

## Search the code

The kernel keeps a list of its own, with the code only. It can be searched:

```js
await session.queryKernelHistory({ n: 20 });                                          // the latest 20
await session.queryKernelHistory({ histAccessType: 'search', pattern: '*mean*' });    // with "mean" in it
await session.queryKernelHistory({ histAccessType: 'range', start: 1, stop: 5 });     // 1 up to 5
```

Each entry is `[session, number, code]`, such as `[0, 2, 'mean(x)']`. The first is always `0`.

| Option | With | Default |
|---|---|---|
| `n` | `tail`, `search` | 100 from Jovian, 10 in the kernel itself |
| `pattern` | `search` | `*`. Use `*` and `?` as wildcards |
| `unique` | `search` | `false` |
| `start`, `stop` | `range` | 1 and 10 |

## Which one?

| | `getHistory()` | `queryKernelHistory()` |
|---|---|---|
| Has | Code and output | Code only |
| After a `restart()` | Still there | Empty |
| While code runs | Answers at once | Waits for it |
| Code run by a Jupyter client | No | Yes |
