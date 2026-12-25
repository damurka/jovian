# What is Jovian?

Jovian is a free, open-source library that lets your app run R, Python and Stata code. You install it from npm and call it from Node.js or Electron.

It runs the real R, Python or Stata on the computer, not a copy of the language. So your users' packages, data and scripts work as they do everywhere else.

```mermaid
flowchart LR
    app["Your app"] -->|code| J["Jovian"]
    J -->|"text, tables, plots, errors"| app
    J --> r["R"]
    J --> py["Python"]
    J --> st["Stata"]
```

## Its goal

**To make R, Python and Stata as easy to use in an app as any other library.**

Starting `Rscript` from a program is easy. The rest is not: keeping variables between two runs, showing output while it comes, catching plots, stopping a loop that never ends, and going on after a crash. Every app that runs such code has to solve this. Jovian does it for you, in the same way for all three languages.

## Who it is for

| You are | With Jovian you can |
|---|---|
| **Building a desktop app** for statistics, data or teaching | Put an R, Python or Stata console, editor or report in it: [a whole example](guides/electron.md) |
| **Building a web app** or an internal tool | Run analyses on your server, and show the results as they come: [a whole example](guides/web-app.md) |
| **Running Shiny apps** | [Serve a folder of them](guides/hosting.md) from one place |
| **Running notebooks for a class or team** | Use it as [the server under JupyterHub](guides/jupyter-server.md#under-jupyterhub), or in place of a Jupyter server |
| **Working with data yourself** | Use the [notebook page](guides/notebook.md) in your browser |

The first two take some code of your own. JavaScript or TypeScript is easiest, and [any language that can send HTTP](guides/writing-a-wrapper.md) works.

## When something else fits better

- **You run one script now and then.** `Rscript` or `python` is enough.
- **You want a full workbench**, with extensions, a terminal and a file manager. Use JupyterLab, RStudio or Positron. JupyterLab can [run on Jovian](guides/jupyter-server.md#behind-jupyterlab).
- **Strangers will send you code.** Jovian doesn't fence code in: it can do whatever the user that runs it can. [Security](guides/security.md#code-from-strangers) says what to put around it.
- **The computer has no R, Python or Stata**, and can't have one. Jovian doesn't bring them along.

## Three ways to run it

| | You start | For |
|---|---|---|
| **As a library** | Your app, which calls Jovian | [Desktop](guides/electron.md) and [web apps](guides/web-app.md) |
| **As a server** | One program, `themisto` | [Notebooks](guides/notebook.md), [Shiny apps](guides/hosting.md), [other languages](guides/writing-a-wrapper.md), or [in place of a Jupyter server](guides/jupyter-server.md) |
| **Under JupyterHub** | The hub, which starts one for each person | [Classes and teams](guides/jupyter-server.md#under-jupyterhub) |

## What works today

| | R | Python | Stata |
|---|---|---|---|
| Text, results and errors, as they come | Yes | Yes | Yes |
| Plots | Yes | Not yet | Yes |
| Widgets and HTML | Yes | Not yet | – |
| Completion and help | Yes | Yes | Yes |
| Variables and tables | Yes | Yes | The dataset |
| Questions to the user | Yes | Yes | – |
| Debugger | Yes | – | – |

[The kernels](kernels.md) has the whole list. Need Python's plots now? Jovian also runs [Jupyter's own Python kernel](guides/with-python.md#not-yet).

## The names you will meet

Jovian means "of Jupiter". The programs in it are named after four of Jupiter's moons:

| Name | What it is |
|---|---|
| **Jovian** | The library that you call, and the name of the whole |
| **Themisto** | Starts the languages, looks after them, and is the server |
| **Elara** | Runs R |
| **Carpo** | Runs Python |
| **Callisto** | Runs Stata |

You only need the first one to begin.

**Next:** [install it](install.md), then [run your first session](getting-started.md).
