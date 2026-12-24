# The playground

The playground is a page for working **on** Jovian. It runs real R, Python and Stata sessions, and shows you every event, the heartbeat and the crashes while you change the kernels.

Do you only want to run code in a browser? Use the [notebook page](notebook.md).

## Start it

In the repository, after a [build from source](../building.md):

```sh
npm run playground:install   # once
npm run playground
```

Open <http://127.0.0.1:4173>, choose **New Kernel Session**, and pick a language. The folders of R, Python and Stata are filled in for you.

> [!WARNING]
> It runs any code it is given. It listens on this computer only: keep it that way.

## Try these

**Interrupt a cell.** Run `Sys.sleep(60)`, and press `Esc` or Interrupt.

**Crash a kernel.** Choose the *Crash kernel* preset. The session shows as crashed and refuses code, until you press **Restart**.

**Answer a question.** Run `readline("Name? ")`. A box appears.

**Complete and get help.** Names appear as you type, and `Tab` takes one. Press `Shift+Tab` on a word for its help.

**Watch the heartbeat.** `HEARTBEAT 0.7ms` is how fast the kernel answers. It stays green while a cell runs, and turns amber or red when the kernel is slow.

**Make an install wait.** Start two R sessions with the same *library path*. Run `library(R6)` in one, and update `R6` in the **Packages** tab of the other. *If a session has it loaded* chooses what happens.

**Reload the page.** The sessions and what they printed are still there.

## Keys

| Key | Does |
|---|---|
| `Shift+Enter` | Run |
| `Tab` | Complete |
| `Shift+Tab`, `Ctrl+I` | Help |
| `Esc` | Close the list, or interrupt |
| `Ctrl+L` | Clear the output |

Cells have no timeout here. Each block of output shows its last 200 000 characters.

## If something doesn't work

| You see | Do this |
|---|---|
| `next: not found` | Run `npm run playground:install` |
| The supervisor is missing | Run `npm run build`, or set `JOVIAN_NATIVE_DIR` |
| R or Python is not filled in | Set `R_HOME` or `PYTHONHOME`, or type the folder |
| The port is in use | Set `PLAYGROUND_PORT=4200` |
| "This session uses R's own library…" | Give the sessions the same *library path* |
| "This Python session has no virtual environment" | Create the session with one. Packages never go into the base Python |

## Settings

Set these before you start it:

| Variable | |
|---|---|
| `PLAYGROUND_PORT` | The port. 4173 |
| `R_HOME`, `R_PATH`, `R_LIBS` | The R to fill in |
| `PYTHONHOME`, `PYTHONPATH`, `VIRTUAL_ENV` | The Python to fill in |
| `STATA_HOME` | The Stata to fill in |
| `JOVIAN_NATIVE_DIR` | The kernels to use. Point it at a copy to rebuild while the playground runs |
| `JOVIAN_DIST_DIR` | The library to use. `dist/lib` |

## Change the playground

It is a Next.js app in [`tools/playground`](../../../tools/playground):

| In | Is |
|---|---|
| `app/api/` | What the server answers |
| `components/` | What you see |
| `lib/client/store.ts` | All that the page knows, as one function |
| `lib/transcript.ts` | What a session printed |
| `lib/server/registry.ts` | The sessions |
| `lib/env.mjs` | Finding R, Python and Stata |

It uses the built library in `dist/lib`. After a change in `lib/` of the repository, run `npm run build:lib` and start it again.

```sh
npm --prefix tools/playground test
npm --prefix tools/playground run typecheck
npm run playground:build && npm run playground:start    # as it runs in production
```

Two rules it keeps:

- What appears by itself, such as names as you type, never waits for a running cell. What you ask for does.
- Only its own page may change anything: `proxy.ts` refuses requests from others.

## As a reference for your own app

Building your own interface? Its code, in `tools/playground`, shows how to:

- stream a session to a browser, and rebuild the page after a reload;
- show completion and help;
- answer questions from code;
- show memory and heartbeat;
- install packages around running sessions.
