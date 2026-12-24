# Hosting Shiny apps

Themisto can serve Shiny apps to visitors. It passes their requests and WebSockets on to R processes that it starts, watches and stops:

```bash
THEMISTO_PASSWORD_HASH='scrypt$…' themisto --port 8899 --apps ~/apps
```

Every subfolder of `~/apps` with an `app.R` or `server.R` is an app, at `http://127.0.0.1:8899/apps/<folder>/`. `/` lists them. Apps you add or remove are noticed within a few seconds. A folder that has an `app.R` itself is one app. For other machines, put an HTTPS proxy in front, as [Themisto as a server](server.md#from-other-machines) describes.

R has to have `shiny`; nothing is installed for an app.

## Who gets in

Visitors log in with the password or the token, unless an app is `public`. **A login is good for the apps, and nothing else.** An app's pages come from the same address as Themisto's API, and that API runs code, so with `--apps` the API takes only the token itself, in the request: a visitor who logged in with the password can't reach it, and neither can a script in an app's page. Give visitors the password, and keep the token to yourself.

Apps are not kept apart from one another. They all run as the user Themisto runs as, and can read what that user can; and because they share an address, a page of one app can make requests to another in its visitor's name. Host together only apps you trust alike.

## Definitions

For more than the defaults, `--apps` takes a JSON file:

```json
{
    "sales": { "appDir": "sales", "processes": 3, "minProcesses": 1 },
    "map": { "appDir": "/srv/map", "public": true, "rLibs": "/srv/map/library", "env": { "MAP_KEY": "…" } }
}
```

| Field | Default | Meaning |
|---|---|---|
| `appDir` | | The app's folder; a relative one is from the file's. |
| `public` | `false` | Visitors need not log in. |
| `processes` | 1 | How many R processes the app may have. |
| `minProcesses` | 0 | How many it has even with no visitor, so that the first need not wait. |
| `connectionsPerProcess` | 20 | With this many visitors on a process, those who come next get another, if `processes` allows. |
| `idleMinutes` | 10 | A process nobody visits is stopped after this long; 0: never. |
| `startSeconds` | 60 | How long it may take to start. |
| `env` | | Environment variables for its processes. |
| `rHome`, `rLibs`, `workingDirectory`, `limits`, … | | As for [a session](../protocol.md#post-sessions--create). The working directory is the app's folder, so an `.Rprofile` there (renv's) is read. |

The file is read once, at the start. The names are letters, digits, `-`, `_` and `.`.

## What Themisto does

- **Starts** an app's process on the first visit, which waits for it, and another when all are full. R does one thing at a time, so a visitor's long calculation holds up those on the same process: more `processes` is what helps.
- **Keeps a visitor on one process**, with a cookie (`themisto-app-<name>`): a Shiny session lives in one R.
- **Starts it again** when it ends under its visitors. Shiny's own page then says that it was disconnected; what the visitor had entered is lost. An app that keeps failing is tried after 1 second, 2, 4, up to a minute, and visitors meanwhile get a 503.
- **Stops** idle ones, letting `onStop()` run.

An app sees itself at `/`, with the usual `X-Forwarded-*` headers. Relative addresses in its pages work, as they do behind any proxy; ones that start with `/` don't. The token and Themisto's cookies are not passed on to it.

## Looking after them

An app's process is a session like any other: `GET /sessions` lists it (with `app`), `GET /sessions/<id>/history` has what it printed, and the memory limit holds for it. Besides (with the token):

| Request | |
|---|---|
| `GET /hosting/apps`, `GET /hosting/apps/<name>` | Its processes (`state`, `sessionId`, `port`, `connections`) and `lastEnd`: when one last ended by itself, the `error`, and the end of its `log`. Visitors are never shown those. |
| `POST /hosting/apps/<name>/restart` | Starts it anew, after a change to its files. Touching a file `restart.txt` in its folder does the same. Visitors are disconnected. |
| `PUT /hosting/apps/<name>` | Adds or replaces an app; the body is a definition. Until Themisto stops: the file is not changed. |
| `DELETE /hosting/apps/<name>` | Stops it and serves it no longer. One that came from a folder comes back unless its folder goes too. |

In JavaScript: `new SessionManager({ apps: 'apps' })` and `manager.request('GET', '/hosting/apps')`.

## What it is not

There are no users with rights of their own, no list of who may see which app, no upload of apps, no usage statistics, and one machine. Shiny Server, Posit Connect and ShinyProxy have some of these.
