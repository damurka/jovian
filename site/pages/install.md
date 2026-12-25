# Install

```bash
npm install @damurka/jovian
```

That is all of Jovian, ready to run. You need no compiler, and nothing is installed into your R or Python.

You also need **Node.js 22.13 or newer**, and the languages you want to run:

| To run | Have this on the computer |
|---|---|
| **R** | R 4.2 or newer |
| **Python** | Python 3 |
| **Stata** | Stata 17 or newer, with a licence |

Jovian finds them by itself. To use a certain one, see [R, Python and Stata environments](guides/environments.md).

## Where it runs

| System | |
|---|---|
| **Windows** | 10 and 11, 64-bit |
| **macOS** | 14 or newer, Apple silicon and Intel |
| **Linux** | Ubuntu 24.04 or as new (glibc 2.39), x64 and arm64 |

On anything else, such as Windows on ARM, [build it from source](building.md#using-your-own-build).

## Check that it works

Save this as `check.mjs`, in a folder where you installed Jovian. It says which languages it finds, and tries each:

```js
import { SessionManager, findRuntime } from '@damurka/jovian';

const manager = new SessionManager();
for (const [language, code] of [['r', 'cat("works")'], ['python', 'print("works")'], ['stata', 'display "works"']]) {
    const found = await findRuntime(language);
    if (!found?.usable) {
        console.log(language, '-', found?.problem ?? 'not found');
        continue;
    }
    try {
        const session = await manager.createSession({ kernelType: language });
        session.on('error', () => {});
        const { success } = await session.execute(code);
        console.log(language, found.version, success ? 'works' : 'does not work');
    } catch (error) {
        console.log(language, found.version, '-', error.message);
    }
}
await manager.stopAll();
```

```text
r 4.6.0 works
python 3.12.10 works
stata 18 works
```

A language that you don't have is no problem. If one that you have doesn't work, [Troubleshooting](troubleshooting.md#starting-a-session) has the message.

## Install R or Python

| | R | Python |
|---|---|---|
| Windows, macOS | From [cran.r-project.org](https://cran.r-project.org) | From [python.org](https://www.python.org/downloads/) |
| Ubuntu, Debian | `sudo apt install r-base` | `sudo apt install python3 libpython3-dev python3-venv` |

## Good to know

- **Don't install with `--omit=optional`.** The part for your system would be left out.
- **`import` or `require()`**, both work.
- **Linux** needs `libuuid`, which nearly every system has.
- **In Docker**, start from an image with glibc 2.39 or newer, such as Ubuntu 24.04. Alpine doesn't work.
- **To ship an app** made with Electron, see [Package it](guides/electron.md#package-it).

There are [environment variables](api/settings.md#environment-variables) for special cases. You can leave them all alone.
