# Settings, logs and error names

Everything that you can set from outside your code, how to see what happens inside, and how to tell errors apart.

| Looking for | Page |
|---|---|
| Options of `new SessionManager()` | [SessionManager](README.md#options) |
| Options of `createSession()` | [Types](types.md#engineoptions) |
| Options of the `themisto` command | [Themisto as a server](../guides/server.md#all-options) |
| Environment variables | [Below](#environment-variables) |

When a setting is there twice, the option in your code wins over the environment variable.

## Environment variables

**Where things are**

| Variable | |
|---|---|
| `R_HOME` | The R to use |
| `PYTHONHOME` | The Python to use |
| `STATA_HOME` | The Stata to use |
| `ARK_PATH` | Where Ark is, for `kernelType: 'ark'` |
| `JUPYTER_PATH` | More folders to look in for Jupyter kernels |
| `JOVIAN_NATIVE_DIR` | The folder with Themisto and the kernels. For [your own build](../building.md#using-your-own-build), and for a [packaged Electron app](../guides/electron.md#package-it) |

**What is printed**

| Variable | |
|---|---|
| `JOVIAN_LOG_LEVEL` | `trace`, `debug`, `info`, `notice` (default), `warn`, `error` or `silent` |
| `JOVIAN_KERNEL_OUTPUT` | Set it to anything to see what the kernels print as they start |
| `ELARA_LOG_LEVEL` | The R kernel's own: `debug`, `info` (default), `warning` or `error` |
| `ADRASTEA_LOG` | `1`: every Jupyter message, too |

**For Themisto**

| Variable | |
|---|---|
| `JOVIAN_SUPERVISOR_TOKEN` | The token that opens it. Left out: a random one |
| `THEMISTO_PASSWORD_HASH` | The password for people, [as a hash](../guides/server.md#who-gets-in) |
| `JUPYTERHUB_ACTIVITY_INTERVAL` | Seconds between two reports to the hub. Default: 300 |

**What R code sees**

| Variable | |
|---|---|
| `JOVIAN_HOST_VERSION`, `JOVIAN_HOST_MODE` | What `rstudioapi::getVersion()` and `getMode()` say |

## See what happens inside

Something is odd? Let everything speak, once:

```sh
JOVIAN_LOG_LEVEL=debug node app.js
```

In PowerShell:

```powershell
$env:JOVIAN_LOG_LEVEL = 'debug'; node app.js
```

To send the messages to your own log, pass a `logger`. It gets all of them, whatever the level:

```js
const manager = new SessionManager({
    logger: (level, message, data) => myLog.write({ level, message, data })
});
```

## Look at every message

Listen to `'message'` for all that a session says:

```js
session.on('message', ({ msgType, content }) => console.log(msgType, content));
```

For a quick look, two options print without any code of yours:

| Option of `createSession()` | Prints |
|---|---|
| `enableLogging: true` | The start of every message |
| `enableMetrics: true` | How many messages a second |

### Middleware

The two options above are middleware: small steps that a message passes through, one after the other. You can use the same pieces on messages that you handle yourself, as in a server that passes them on to a page:

```js
import { MiddlewareChain } from '@damurka/jovian';

const chain = new MiddlewareChain();
chain.use({
    name: 'hide-paths',
    process: (message) => message.replaceAll('/home/ada', '~')
});

const text = await chain.process(JSON.stringify({ text: 'Saved to /home/ada/plot.png' }));
console.log(text);                     // {"text":"Saved to ~/plot.png"}
```

Each step gets text and returns text. You can't add steps to a session itself. For most things, a listener for `'message'` is simpler.

## Error names

Most errors are told apart by their [message](README.md#errors-and-timeouts). Three have a name of their own, for [installing packages](../guides/packages.md). Compare with the constants:

```js
import { R_PACKAGES_OFFLINE, PACKAGES_IN_USE } from '@damurka/jovian';

try {
    await manager.ensureRPackage(request, options);
} catch (error) {
    if (error.name === R_PACKAGES_OFFLINE) showMessage('Connect to the internet once, to install the R packages.');
    else if (error.name === PACKAGES_IN_USE) tryAgainLater(error.sessions);
    else throw error;
}
```

| Constant | `error.name` | |
|---|---|---|
| `R_PACKAGES_OFFLINE` | `RPackagesOffline` | The repositories can't be reached, and what is there won't do |
| `PYTHON_PACKAGES_OFFLINE` | `PythonPackagesOffline` | The same for Python |
| `PACKAGES_IN_USE` | `PackagesInUse` | With `whenInUse: 'defer'`: sessions use the package. `error.sessions` are their ids |

**Errors in the code that ran** aren't thrown. They are in `result.error`, and the language's own name for them is in the last message:

```js
const { ename, evalue } = result.output.at(-1).content;    // 'ZeroDivisionError', 'division by zero'
```
