# Jovian

<div class="hero wide">
<div>
<h1>R, Python and Stata, inside your app</h1>
<p>Jovian runs the real thing from Node.js and Electron. Send code, and get back what it prints, plots and returns, as it happens.</p>
<p class="actions"><a class="go" href="../docs/getting-started.md">Run your first session</a> <code>npm install @damurka/jovian</code></p>
</div>
<img src="/jovian/jupiter.svg" width="640" height="560" alt="Jupiter with four of its moons: Elara runs R, Carpo runs Python, Callisto runs Stata, and Themisto looks after them.">
</div>

## Code goes in, results come out

A plot arrives as a picture, a table as a table and an error with its traceback. Both answers below came from Jovian.

<div class="shown">

```typescript
const r = await manager.createSession({ kernelType: 'r' });

await r.execute(`
  fit <- lm(mpg ~ wt, data = mtcars)
  plot(mpg ~ wt, mtcars, pch = 19, col = "#b5552f")
  abline(fit, lwd = 3)
`);
```

<figure><img src="/jovian/plot.png" width="840" height="840" alt="R's plot of miles per gallon against weight for 32 cars, with a falling regression line"></figure>
</div>

<div class="shown">

```typescript
const py = await manager.createSession({ kernelType: 'python' });

await py.execute(`
  from statistics import mean, stdev
  heights = [162, 171, 168, 180, 175]
  {"mean": mean(heights), "sd": round(stdev(heights), 2)}
`);
```

<figure><pre>{'mean': 171.2, 'sd': 6.83}</pre></figure>
</div>

## What will you build?

<div class="cards">
<a href="../docs/guides/sessions-lifecycle.md"><b>A desktop app that runs R or Python</b> Start, restart and share sessions, and find them again after the window reloads.</a>
<a href="../docs/guides/server.md"><b>A web app with live kernels</b> Let browsers and other machines in, with a token, a password or your own login.</a>
<a href="../docs/guides/hosting.md"><b>A home for Shiny apps</b> Point Themisto at a folder. It starts, watches and stops the apps for you.</a>
<a href="../docs/guides/jupyter.md"><b>Kernels for Jupyter</b> Use Jovian's kernels in JupyterLab, or any installed Jupyter kernel from Jovian.</a>
<a href="../docs/guides/notebook.md"><b>Notebooks, ready to use</b> Write and run R, Python and Stata in your browser. Nothing to build.</a>
<a href="../docs/guides/interactive-input.md"><b>A console that asks questions</b> Answer <code>readline()</code> and <code>input()</code> from your own interface.</a>
</div>

## Notebooks in your browser

Themisto can serve a notebook page: plots, maths, completion and help, saved as ordinary `.ipynb` files. [Start one](../docs/guides/notebook.md).

<img class="picture" src="/jovian/images/notebook.png" width="1920" height="1350" alt="A notebook with menus and an outline, R cells with their results, and the variables beside them">

## Made to keep running

<div class="facts">
<p><b>One process each</b> A long loop never holds up another session, and a crash takes down only its own.</p>
<p><b>Stop means stop</b> Interrupt a busy loop or a sleeping call, and the session is ready for more, variables and all.</p>
<p><b>Closed until you open it</b> Themisto answers only the program that started it. Everyone else is let in by you.</p>
</div>

## Find your way

<div class="cards">
<a href="../README.md#install"><b>Install</b> What you need on Windows, Linux and macOS.</a>
<a href="../docs/api/README.md"><b>Look it up</b> Every class, option and event of the library.</a>
<a href="../docs/troubleshooting.md"><b>Something is wrong</b> Error messages, what causes them and what to do.</a>
</div>

These pages describe the `main` branch. The [changelog](../CHANGELOG.md) lists what is not in a release yet under "Unreleased".
