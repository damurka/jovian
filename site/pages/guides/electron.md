# Build a desktop app with Electron

A window with a box for R code, a Run and a Stop button, and the results below. It is a small app, but it has what a big one needs: R runs outside the window, a crash doesn't take the app along, and nothing is left behind when it closes.

```mermaid
flowchart LR
    subgraph window ["The window"]
        page["window.js"]
    end
    subgraph main ["The main process"]
        jovian["Jovian"]
    end
    page -->|"run, stop"| jovian
    jovian -->|"output, ended"| page
    jovian --> r["R"]
```

**Jovian belongs in the main process.** The window has no Node.js, and should have none. It sends code and gets messages.

## 1. Make the project

```sh
mkdir r-window
cd r-window
npm init -y
npm install @damurka/jovian
npm install --save-dev electron
```

In `package.json`, set these two:

```json
{
    "type": "module",
    "main": "main.js"
}
```

## 2. The main process

`main.js` owns R:

<!-- code: ../../../examples/electron/main.js -->

## 3. The bridge

`preload.cjs` says what the window may ask for. Nothing else gets through:

<!-- code: ../../../examples/electron/preload.cjs -->

## 4. The window

`index.html`:

<!-- code: ../../../examples/electron/index.html -->

`window.js`:

<!-- code: ../../../examples/electron/window.js -->

## 5. Run it

```sh
npx electron .
```

Press **Run**: a summary and a histogram appear. Then try what usually goes wrong:

| Run this | You see |
|---|---|
| `Sys.sleep(60)`, then press Stop | It stops, and `x` is still there |
| `log("a")` | The error, in red |
| `quit()` | "R has ended". Run something, and there is a new R |

## Why it is built this way

- **R starts with the first Run**, so the window opens at once. To have R ready sooner, call `start()` when the window opens.
- **`timeout: 0`**: a person is watching and has a Stop button. Without it, code is stopped after 30 seconds.
- **The page builds text and pictures, never HTML**, and its `Content-Security-Policy` allows no foreign scripts. For [HTML results](running-code.md#show-all-of-it-in-a-page), add a sandboxed frame.
- **`before-quit`** gives R five seconds to end by itself. If your app crashes, its sessions end too.

## Package it

Packagers such as electron-builder put your app in one file, `app.asar`. **Programs can't be started from inside it**, so Jovian's must stay outside. For electron-builder, in `package.json`:

```json
{
    "build": {
        "asarUnpack": ["**/node_modules/@damurka/jovian-*/**"]
    }
}
```

Jovian then finds them by itself. **Up to 0.3.0 it needs help**, or you get `spawn … themisto.exe ENOENT`: that is why `main.js` sets `JOVIAN_NATIVE_DIR` when `app.isPackaged`. With a newer Jovian you can delete those lines.

- **Build on each system you ship for.** npm installs only the kernels of the computer it runs on.
- **On macOS**, sign and notarize the unpacked programs with the rest of your app.

## R on your user's computer

Jovian brings the kernel, not R. Look for it first, and say what is missing:

```js
import { findRuntime } from '@damurka/jovian';

const r = await findRuntime('r', { minVersion: '4.2.0' });
if (!r?.usable) showMessage(r?.problem ?? 'Please install R from https://cran.r-project.org');
```

[Environments](environments.md#choosing-at-runtime) shows how to let people choose, and [Installing packages](packages.md) how to get the packages you need.

## Next

- [Console or editor](console.md): completion and help for the box
- [R's dialogs in your app](dialogs.md): open files and ask questions from R code
- [Session lifecycle](sessions-lifecycle.md#finding-a-session-again): keep R running when the window reloads
