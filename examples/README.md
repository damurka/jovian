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
