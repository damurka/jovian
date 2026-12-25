# Jovian

[![CI](https://github.com/damurka/jovian/actions/workflows/ci.yml/badge.svg?event=pull_request)](https://github.com/damurka/jovian/actions/workflows/ci.yml)

**[Documentation](https://jovian.damurka.com/)** · [Get started](https://jovian.damurka.com/get-started/first-session) · [Guides](https://jovian.damurka.com/guides) · [Reference](https://jovian.damurka.com/reference) · [Changelog](CHANGELOG.md)

Jovian is a library that lets your app run **R**, **Python** and **Stata** code, from Node.js or Electron. You send code, and get back text, results, plots and errors as they come.

It is for developers of desktop apps, web apps and tools for statistics, data and teaching. The goal: these languages as easy to use in an app as any other library. [What is Jovian?](https://jovian.damurka.com/get-started/what-is-jovian) says more, and when something else fits better.

Every session is a process of its own. A slow one holds up no other, and one that crashes takes nothing else down.

## Install

```bash
npm install @damurka/jovian
```

You need Node.js 22.13 or newer, and the languages you want to run: R 4.2, Python 3 or Stata 17, or newer. No compiler. It runs on Windows, macOS and Linux; [Install](https://jovian.damurka.com/get-started/install) has the versions.

## Use

```typescript
import { SessionManager } from '@damurka/jovian';

const manager = new SessionManager();

const r = await manager.createSession({ kernelType: 'r', workingDirectory: '/projects/analysis' });
const result = await r.execute('x <- 1:10; mean(x)');
console.log(result.success, result.output);

const py = await manager.createSession({ kernelType: 'python' });
console.log((await py.execute('sum(range(1, 11))')).success);

const stata = await manager.createSession({ kernelType: 'stata' });
await stata.execute('sysuse auto, clear\nregress price mpg weight');

await manager.stopAll();
```

[Your first session](https://jovian.damurka.com/get-started/first-session) goes through it step by step.

## What else it does

- [Notebooks](https://jovian.damurka.com/get-started/notebook) in your browser, with nothing to build.
- [Sessions](https://jovian.damurka.com/guides/sessions/lifecycle) you can interrupt, restart, share and find again.
- [In place of a Jupyter server, or under JupyterHub](https://jovian.damurka.com/guides/servers-and-hosting/jupyter-server), with R, Python and Stata.
- [A server](https://jovian.damurka.com/guides/servers-and-hosting/server) for browsers and other computers, and [hosting for Shiny apps](https://jovian.damurka.com/guides/servers-and-hosting/hosting).
- [Jupyter](https://jovian.damurka.com/guides/servers-and-hosting/jupyter): Jovian's kernels run there, and Jupyter's kernels run here.
- [Other languages](https://jovian.damurka.com/guides/other-languages/wrapper): use it from Python, C#, Go or anything with HTTP.

Something wrong? Look in [Troubleshooting](https://jovian.damurka.com/get-started/troubleshooting), or [open an issue](https://github.com/damurka/jovian/issues/new/choose).

## Contributing

Issues and pull requests are welcome. [Contributing](CONTRIBUTING.md) takes you through your first change.

## Licence

[MIT](LICENSE). Adrastea, the C++ under the kernels, began as a fork of QuantStack's xeus and xeus-zmq, under the BSD 3-Clause licence. [Third-party notices](THIRD_PARTY_NOTICES.md) has their notice, and those of the libraries in the programs.
