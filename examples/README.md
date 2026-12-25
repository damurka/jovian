# Examples

Whole programs to run and change. Each does one thing.

In a copy of the repository, [build it](https://jovian.damurka.com/contributing/building) first, then run them from its folder. In a project of your own, `npm install @damurka/jovian` and import from `'@damurka/jovian'`.

## Run some R

Create a session, run code, show what it prints, and stop: [`simple-execute.js`](basic/simple-execute.js).

```sh
node examples/basic/simple-execute.js
```

<!-- code: basic/simple-execute.js -->

There is one [in TypeScript](basic/simple-execute.ts) too.

## Show results in a page

Text, a plot and an error from R, written to a web page: [`results-to-html.js`](basic/results-to-html.js). The guide, with the whole program, is [Run code and show its results](https://jovian.damurka.com/guides/build-an-app/running-code).

```sh
node examples/basic/results-to-html.js
```

## A web app

A server and a page. Every visitor has an R of their own: [`web-app`](web-app/server.js). The guide is [Build a web app](https://jovian.damurka.com/guides/build-an-app/web-app).

```sh
node examples/web-app/server.js
```

## A desktop app

A window with a box for R code, made with Electron: [`electron`](electron/main.js). The guide is [Build a desktop app](https://jovian.damurka.com/guides/build-an-app/electron).

```sh
npx electron examples/electron
```

## A console

Completion, help, code of several lines and Ctrl+C, in your terminal: [`console.js`](interactive/console.js). The guide is [Build a console or an editor](https://jovian.damurka.com/guides/build-an-app/console).

```sh
node examples/interactive/console.js r
```

## Two sessions at once

One session sleeps for five seconds. The other answers meanwhile: [`two-sessions.js`](advanced/two-sessions.js). It also shows how to end well on Ctrl+C.

```sh
node examples/advanced/two-sessions.js
```

<!-- code: advanced/two-sessions.js -->

## Ask the user

R and Python ask a question, and your terminal answers: [`ask-for-input.ts`](interactive/ask-for-input.ts). The guide is [Interactive input](https://jovian.damurka.com/guides/sessions/interactive-input).

```sh
node examples/interactive/ask-for-input.ts
```

<!-- code: interactive/ask-for-input.ts -->

## A client in Python

Jovian without JavaScript, in about a hundred lines: [`jovian.py`](python-client/jovian.py). The guide is [A wrapper in another language](https://jovian.damurka.com/guides/other-languages/wrapper).

```sh
pip install websocket-client
python examples/python-client/jovian.py dist/native/Release/themisto
```

<!-- code: python-client/jovian.py -->

## Measure it

| Program | Measures |
|---|---|
| [`elara-vs-ark.ts`](benchmarks/elara-vs-ark.ts) | Jovian's R kernel beside [Ark](https://jovian.damurka.com/reference/themisto-and-kernels/kernels#ark-r-posits-kernel----experimental) |
| [`hera-overhead.ts`](benchmarks/hera-overhead.ts) | What the kernel adds to R code |
| [`r-execute-cases.ts`](r-execute-cases.ts) | Not time: writes all that a session sends for a set of cells, to compare before and after a change |
