# Working with R

What R code does in Jovian, and what your app can do with R beyond running code.

```js
const session = await manager.createSession({ kernelType: 'r', workingDirectory: '/projects/analysis' });
```

Your R is used as it is: your packages, your `.Rprofile`. Which R that is, you can [choose](environments.md#r).

## What shows

| R code | You get |
|---|---|
| `mean(x)` as the last line | `execute_result`, as R prints it |
| `mean(x)` before the last line | Nothing. Use `print()` |
| `print()`, `cat()` | Text on `stdout` |
| `message()`, `warning()` | Text on `stderr` |
| `plot()`, a ggplot | `display_data` with a picture |
| A plotly chart or another widget | `display_data` with `text/html` |
| `stop()` | `error`, with the calls that led to it |

## Plots

A plot arrives when it is complete. Set its size in inches, for all that follow:

```r
options(repr.plot.width = 10, repr.plot.height = 5)      # shown 600 pixels wide, with 1200 in the file
```

And its kind:

```r
options(jupyter.plot_mimetypes = "image/svg+xml")        # sharp at every size
```

`image/png` is what you get without this. `image/jpeg` and `application/pdf` work too.

To let a plot fill your page, set the width before you run the code, and again when the window changes:

```js
await session.execute(`options(repr.plot.width = ${Math.round(area.clientWidth / 60)})`, { silent: true });
```

## Tables

A data frame as the last value is text, as in R's console. For more, choose:

| You want | Do |
|---|---|
| A table that scrolls and sorts in your app | [`readTable()`](data.md): any size, page by page |
| HTML in between the output | `.elara.display(head(cars))`, with the R package `IRdisplay` |
| All the numbers in JavaScript | [JSON](running-code.md#get-a-value-not-text) |

## Widgets

plotly, DT, leaflet and others made with `htmlwidgets` come as one whole HTML page. Show it in a frame, as [Run code](running-code.md#show-all-of-it-in-a-page) does. They need pandoc for that: if it isn't on the `PATH`, pass its folder as `pandocPath`.

## Show something of your own

```r
.elara.display_data(list("text/html" = "<b>Done</b>"))
.elara.display_data(list("application/json" = list(step = 3, of = 10)))
```

The second one is a simple way to send data to your app: listen for `display_data`, and read `content.data['application/json']`.

These names start with a dot, so they hide none of yours. They are there in every session, with no package to load.

## Packages

```js
const [shiny] = await session.r.packagesInstalled(['shiny'], { shiny: '1.8' });
if (!shiny.installed) await session.r.installPackages(['shiny']);
```

This is for a package manager in your app: [all its methods](../api/session.md#r-packages-sessionr). To make sure of the packages your app itself needs, there is [a better way](packages.md).

## Help

```js
const url = await session.r.helpUrl('mean');              // a page to show in a browser or a frame
const { data } = await session.inspect('mean');           // the same as text and HTML
```

## Between two runs

R goes on while no code runs: `later` callbacks, promises, and plumber or httpuv servers. So this works, and the session stays free for more:

```r
server <- httpuv::startServer("127.0.0.1", 8000, list(
    call = function(request) list(status = 200L, headers = list("Content-Type" = "text/plain"), body = "hi")
))
```

A Shiny app is different, as it keeps R busy. Start it with [`createShiny()`](../api/session.md#shiny-sessionr).

## What is different from RStudio

| | |
|---|---|
| `View(x)` | Shows the table in the output, or [your app](dialogs.md) shows it |
| `browser()`, breakpoints | Need [a debugger in your app](debugging.md) |
| `rstudioapi` | Works when [your app answers](dialogs.md) |
| `quit()` | Ends the session: your app gets `'exit'` |

## Next

- [Variables and tables](data.md)
- [R's dialogs in your app](dialogs.md)
- [Two-way messages](comms.md)
- [The kernel behind it](../kernels.md#elara-r)
