# Run R, Python and Stata in Node.js and Electron

:::hero R, Python and Stata, inside your app
Jovian runs the real thing from Node.js and Electron. Send code, and get back what it prints, plots and returns, as it happens.

[Run your first session](pages/getting-started.md) `npm install @damurka/jovian`

![Jupiter with four of its moons: Elara runs R, Carpo runs Python, Callisto runs Stata, and Themisto looks after them.](/jupiter.svg)
:::

## What is Jovian?

Jovian is a free, open-source library that lets your app run R, Python and Stata code. It uses the ones on the computer, with their packages, and gives you every result to show as you like. [More about it](pages/what-is-jovian.md).

:::facts
- **Its goal** To make R, Python and Stata as easy to use in an app as any other library.
- **Who it is for** Developers of desktop apps, web apps and tools for statistics, data and teaching.
- **Also without an app** Run it as a [Jupyter server or under JupyterHub](pages/guides/jupyter-server.md), or let it host Shiny apps.
:::

## Code goes in, results come out

A plot arrives as a picture, a table as a table and an error with its traceback. Both answers below came from Jovian.

:::result
```typescript
const r = await manager.createSession({ kernelType: 'r' });

await r.execute(`
  fit <- lm(mpg ~ wt, data = mtcars)
  plot(mpg ~ wt, mtcars, pch = 19, col = "#b5552f")
  abline(fit, lwd = 3)
`);
```
@result
![R's plot of miles per gallon against weight for 32 cars, with a falling regression line](/plot.png)
:::

:::result
```typescript
const py = await manager.createSession({ kernelType: 'python' });

await py.execute(`
  from statistics import mean, stdev
  heights = [162, 171, 168, 180, 175]
  {"mean": mean(heights), "sd": round(stdev(heights), 2)}
`);
```
@result
`{'mean': 171.2, 'sd': 6.83}`
:::

## What will you build?

:::cards
- [A desktop app that runs R or Python](pages/guides/electron.md): A whole Electron app to start from: run, stop, plots, and what to do after a crash.
- [A web app with live results](pages/guides/web-app.md): A server and a page to start from. Every visitor has an R of their own.
- [A home for Shiny apps](pages/guides/hosting.md): Point Themisto at a folder. It starts, watches and stops the apps for you.
- [A Jupyter server, or one for each user of JupyterHub](pages/guides/jupyter-server.md): One program, with R, Python and Stata, in place of a Jupyter server.
- [Notebooks, ready to use](pages/guides/notebook.md): Write and run R, Python and Stata in your browser. Nothing to build.
- [A console or an editor](pages/guides/console.md): Names completed with Tab, help, several lines, and Ctrl+C.
:::

## Notebooks in your browser

Themisto can serve a notebook page: plots, maths, completion and help, saved as ordinary `.ipynb` files. [Start one](pages/guides/notebook.md).

![A notebook with menus and an outline, R cells with their results, and the variables beside them](pages/guides/images/notebook.png)

## Made to keep running

:::facts
- **One process each** A long loop never holds up another session, and a crash takes down only its own.
- **Stop means stop** Interrupt a busy loop or a sleeping call, and the session is ready for more, variables and all.
- **Closed until you open it** Themisto answers only the program that started it. Everyone else is let in by you.
:::

## Find your way

:::cards
- [Install](pages/install.md): What you need on Windows, Linux and macOS.
- [Look it up](pages/api/README.md): Every class, option and event of the library.
- [Something is wrong](pages/troubleshooting.md): Error messages, what causes them and what to do.
:::

These pages describe the `main` branch. The [changelog](../CHANGELOG.md) lists what is not in a release yet under "Unreleased".
