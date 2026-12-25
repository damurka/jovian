# Contributing to Jovian

Thanks for helping. Bug reports, fixes, docs and new ideas are all welcome.

| You want to | Do this |
|---|---|
| Report a bug, or ask something | Look in [Troubleshooting](https://jovian.damurka.com/get-started/troubleshooting), then [open an issue](https://github.com/damurka/jovian/issues/new/choose) |
| Fix something small, or the docs | Send a pull request |
| Add an option or a platform, or change how it works | Open an issue first, so that we agree before you write code |
| Report a security problem | Use the repository's **Security** tab, not an issue |

## Your first change

**1. Build it.** You need a C++ compiler, CMake, vcpkg, Node.js and R. [Building from source](https://jovian.damurka.com/contributing/building) says how to get them.

```sh
npm install
npm run build
npm test
```

**2. Make a branch, and change something.** [Development](https://jovian.damurka.com/contributing/development) says what to run after each kind of change.

**3. Add a test.** Every change in what Jovian does needs one. Use the simplest kind that can catch the bug: C++, TypeScript without kernels, or real sessions.

**4. Check it:**

```sh
npm run format
npm test
```

**5. Open a pull request** against `main`. Say why, and which systems you tried it on.

## What we look for

- **It works everywhere.** GitHub tests Windows, Linux and macOS, and all must be green.
- **One purpose.** No other clean-ups on the way, and nothing for needs that may come later.
- **Comments say why**, not what. Names say what. Leave out the task or the issue: that belongs in the commit message.
- **The docs change with the code.** So does the README, if it is about installing or using Jovian.
- **No new dependencies** without talking first. The npm package has none, on purpose.
- **Small commits**, with a short title and a text that says why.
- **Nothing that doesn't belong**: secrets, `dist/`, `vcpkg_installed/`, files of your editor.

> [!IMPORTANT]
> A test that fails on one system only is a bug to understand, not a job to run again. It is most often a race. The macOS failures we once had were a real one, and running again only hid it.

## Changing the C++

Read [Architecture](https://jovian.damurka.com/contributing/architecture) first. Two things matter most:

- **ZeroMQ sockets are not made for several threads.** One that two threads use needs a lock, as `DealerChannel` has.
- **R and Python run on one thread.** Call them from nowhere else.

Interrupting and shutting down work differently on Windows and elsewhere. Test both.

TypeScript is strict, with ES modules and `.js` in imports. C++ is C++23.

## Versions

You don't change them. A maintainer [releases](https://jovian.damurka.com/contributing/releasing) by pushing a tag.

## Licence

Jovian is [MIT licensed](LICENSE), and so is what you contribute. The R code in `packages/hera` has [its own licence](packages/hera/LICENSE.md). [Third-party notices](THIRD_PARTY_NOTICES.md) lists what Jovian builds on.
