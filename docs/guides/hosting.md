# Hosting Shiny apps

Put your Shiny apps in a folder, and Themisto serves them. It starts an app's R when someone visits, watches it, and starts it again if it fails.

```mermaid
flowchart LR
    v1["Visitors"] --> T["Themisto"]
    T -->|"/apps/sales/"| a["R: sales"]
    T -->|"/apps/survey/"| b["R: survey"]
```

## Serve your first app

**1. Make a folder with an app in it.** The app is a folder with an `app.R` (or `server.R`), such as `apps/hello/app.R`:

```r
library(shiny)
shinyApp(
    fluidPage(sliderInput("n", "How many?", 1, 100, 50), plotOutput("plot")),
    function(input, output) output$plot <- renderPlot(hist(rnorm(input$n)))
)
```

R needs the `shiny` package. Jovian installs nothing for your apps.

**2. Choose a password** for your visitors. Type it when asked, and copy the line it prints:

```bash
themisto --hash-password
```

**3. Start Themisto** with that line as the password:

```bash
THEMISTO_PASSWORD_HASH='scrypt$…' themisto --port 8899 --apps apps
```

**4. Open** `http://127.0.0.1:8899/apps/hello/` and log in. `http://127.0.0.1:8899/` lists all your apps.

Add another folder, and it is served within a few seconds.

`themisto` is in the npm package for your system: `node_modules/@damurka/jovian-<os>-<cpu>/bin`.

## Change an app

Edit its files, then make or touch a file `restart.txt` in its folder. The app starts anew, and its visitors are disconnected.

## Let people in from other computers

Put a web server that does HTTPS in front, as [Themisto as a server](server.md#from-other-machines) shows.

> [!IMPORTANT]
> Give visitors the password, never the token. With the password they can use the apps and nothing else. The token can run any code.

An app that is [`public`](#give-each-app-its-own-settings) needs no login.

## Give each app its own settings

Pass a JSON file instead of a folder:

```json
{
    "sales": { "appDir": "sales", "processes": 3, "minProcesses": 1 },
    "map": { "appDir": "/srv/map", "public": true, "env": { "MAP_KEY": "…" } }
}
```

```bash
themisto --port 8899 --apps apps.json
```

| Setting | Default | |
|---|---|---|
| `appDir` | | The app's folder. A relative one starts from this file |
| `public` | `false` | No login needed |
| `processes` | 1 | How many R processes the app may have |
| `minProcesses` | 0 | How many it always has, so that the first visitor need not wait |
| `connectionsPerProcess` | 20 | With this many visitors on one process, the next get another |
| `idleMinutes` | 10 | An unused process stops after this. 0: never |
| `startSeconds` | 60 | How long the app may take to start |
| `env` | | Environment variables |
| `rHome`, `rLibs`, `limits`, … | | As for [a session](../protocol.md#post-sessions--create) |

The file is read when Themisto starts. Names may have letters, digits, `-`, `_` and `.`.

## If an app is slow

R does one thing at a time. One visitor's long calculation holds up everyone on the same process. Raise `processes`.

If only the first visit is slow, R is starting. Set `minProcesses` to 1.

## If an app fails

Ask Themisto. The answer has the `error` and the end of the app's `log`:

```bash
curl -H "Authorization: Bearer $TOKEN" http://127.0.0.1:8899/hosting/apps/hello
```

Visitors never see these. While the app is down they get a 503 page, and Themisto tries again after 1 second, then 2, 4, up to a minute. What a visitor had typed in is lost.

| Request | |
|---|---|
| `GET /hosting/apps` | All apps, with their processes |
| `GET /hosting/apps/<name>` | One app, and how it last ended: `lastEnd` |
| `POST /hosting/apps/<name>/restart` | Starts it anew |
| `PUT /hosting/apps/<name>` | Adds or replaces one until Themisto stops. Send its settings |
| `DELETE /hosting/apps/<name>` | Stops it. One from a folder comes back while its folder is there |

## From JavaScript

```js
const manager = new SessionManager({ apps: 'apps' });
const apps = await manager.request('GET', '/hosting/apps');
```

## Good to know

- **Apps are not kept apart.** All run as the same user, can read that user's files, and share one address. Host together only apps you trust alike.
- **Links in an app** must be relative. An address that starts with `/` goes to Themisto, not to the app.
- **A visitor stays on one process**, by a cookie. When the process is stopped for being idle, `onStop()` runs.
- **An `.Rprofile`** in the app's folder is read, so renv works.
- **Not included:** accounts for each person, who may see which app, uploading apps, usage statistics, and several machines. Shiny Server, Posit Connect and ShinyProxy have some of these.
