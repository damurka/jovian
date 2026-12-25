# Development

Change something in Jovian, test it, and open a pull request. First [build it from source](building.md) once.

## Make a change

| You change | Then run | Test with |
|---|---|---|
| `lib/`, the TypeScript | `npm run build:lib` | `npm run test:unit`, `npm run test:integration` |
| `native/`, the C++ | `npm run build:native` | `npm test` |
| `packages/hera/`, the R code | `npm run build:native` | `npm run test:hera`, then `npm run test:integration` |
| `packages/notebook/`, the notebook page | `npm run build:notebook` | `npm test` and `npm run test:browser`, in that folder |
| `site/` | `npm run build:site` | [The preview](#the-documentation-site) |

Before you open a pull request:

```sh
npm run format
npm test
```

To try your change by hand, use the [playground](guides/playground.md).

> [!IMPORTANT]
> The TypeScript tests use the compiled library in `dist/lib`. Without `npm run build:lib`, you test your old code.

## Where things are

| Folder | Has |
|---|---|
| `lib/` | The TypeScript library |
| `native/` | The C++: Adrastea, the kernels and Themisto. See [Architecture](architecture/overview.md) |
| `packages/hera/` | The R code inside Elara |
| `packages/notebook/` | The [notebook page](guides/notebook.md), in React |
| `test/unit/lib/` | TypeScript tests without kernels |
| `test/integration/` | Tests with real sessions |
| `native/test/` | C++ tests |
| `examples/` | Examples to run |
| `tools/` | The playground, and the kernelspec generator |
| `scripts/` | What the `npm run` commands do |
| `site/` | This documentation (`pages/`), and what makes the site of it |
| `dist/` | Everything that is built. Not in Git |

## Tests

| | Command | Needs |
|---|---|---|
| **C++** | `npm test`, its first part | R. Python and Stata for their own tests |
| **hera** | `npm run test:hera` | R with `testthat` |
| **TypeScript** | `npm run test:unit` | Nothing. The sessions are fakes |
| **Integration** | `npm run test:integration` | The programs, and R. Python and Stata for their own tests |
| **Playground** | `npm --prefix tools/playground test` | |

A test skips itself when what it needs isn't there. `npm test` gives up after 20 minutes.

**Only some of the C++ tests:**

```sh
ctest --test-dir dist/native-test -C Release -R CellQueueTest --output-on-failure
dist/native/Release/session_registry_test --gtest_filter=*Interrupt*
```

<details>
<summary>What each C++ test covers</summary>

| Test | Covers |
|---|---|
| `MessageTest`, `MiddlewareTest`, `AuthenticationTest`, `ZmqSerializerTest`, `KernelConfigurationTest`, `ClientZmqTest`, `ClientHeartbeatTest`, `ClientHandshakeZmqTest` | Messages and how they travel. No R needed |
| `ElaraTest` | How `elara` fails to start |
| `KernelProcessTest` | Starting, watching and killing a process |
| `SessionRegistryTest` | A real `elara`, with races. About 25 s |
| `CarpoTest` | A real Python |
| `CallistoTest` | A real, licensed Stata |
| `CallistoStataTextTest` | Stata's text. No Stata needed |
| `ServerTest` | Who may connect, and several clients |
| `CellQueueTest` | Timeouts, interrupts, `stopOnError`, history |
| `RuntimesTest` | Finding R, Python and Stata |
| `RCodeTest` | Reading R code |
| `PackagesTest` | The steps of an install, without R or pip |

</details>

**When you write a test**

- Give every `Session` an `'error'` listener, or an error in its code ends the tests.
- Start few sessions. Each takes most of a second.
- In C++, don't hold a lock that your `onMessage` needs while you call `stopSession()`. Messages keep coming during the stop.
- To see what a change in `hera` does to the output, run `examples/r-execute-cases.ts` before and after, and compare.

## When something goes wrong

**A session doesn't start.** See what the kernel says:

```sh
JOVIAN_LOG_LEVEL=debug node your-script.js
```

`trace` shows the queue, the requests and the timeouts too.

**Is it the kernel or Themisto?** Run the kernel [in Jupyter](guides/jupyter.md), without Themisto. Or talk to Themisto [with curl](guides/writing-a-wrapper.md#try-it-with-curl), without the library.

**A crash.** The message has the exit code: `0xc0000005` is an access violation. On Windows, the Event Viewer's Application log names the module.

**A C++ test hangs.** Most often a lock was never let go, or two threads used one ZeroMQ socket.

**Data races.** ThreadSanitizer finds them, on Linux:

<details>
<summary>How to run it</summary>

The libraries have to be built with it too, or it reports races that aren't there. This does that. Only Themisto is checked:

```sh
cmake -S . -B dist/tsan -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_OVERLAY_TRIPLETS="$PWD/vcpkg-triplets" -DVCPKG_TARGET_TRIPLET=x64-linux-tsan \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS="-fsanitize=thread -fno-omit-frame-pointer" \
  -DJOVIAN_BUILD_ELARA=OFF -DJOVIAN_BUILD_CARPO=OFF -DJOVIAN_BUILD_CALLISTO=OFF
cmake --build dist/tsan --target themisto
```

Copy `dist/native/RelWithDebInfo/themisto` over the one in a copy of `dist/native/Release`, and test with it:

```sh
TSAN_OPTIONS="suppressions=$PWD/native/test/tsan.supp log_path=/tmp/tsan exitcode=0" npm run test:integration
```

Each process with a race writes `/tmp/tsan.<pid>`. There should be none.

</details>

## CMake options

| Option | Default | |
|---|---|---|
| `JOVIAN_BUILD_ELARA`, `JOVIAN_BUILD_CARPO`, `JOVIAN_BUILD_CALLISTO`, `JOVIAN_BUILD_THEMISTO` | ON | Build that program |
| `JOVIAN_BUILD_TESTS` | OFF | Build the C++ tests |
| `JOVIAN_SANITIZE_ADDRESS` | OFF | Look for memory errors |

Tests are configured in a folder of their own, `dist/native-test`, but their programs land beside the others in `dist/native/Release`.

On Windows, `elara` gets a stack of 128 MiB: deep R code overflowed the usual one.

## What happens to a pull request

GitHub builds and tests it on Windows x64, Linux x64 and arm64, and macOS x64 and arm64, with `.github/workflows/ci.yml`. It can be merged when that is green and it is up to date with `main`, so nothing is tested again on `main`. Stata's tests can't run there: run them yourself if you change Callisto.

**Only the documentation?** A pull request that changes nothing but `site/`, `examples/` and the Markdown files at the top of the repository skips the kernels and their tests. The site is built and its links are checked, and that takes a few minutes.

[Releasing](releasing.md) is separate.

## Adding a kernel

1. [Write the kernel](cpp-usage.md#write-a-kernel-for-another-language).
2. Add a CMake target for it.
3. Add its program to `kernelExePaths` in `native/src/themisto/main.cpp`, under a new `kernelType`.

## The documentation site

<https://jovian.damurka.com/> is made from `site/pages/`, `CHANGELOG.md`, a few other files and the comments in `lib/`. [`site/`](..) makes it, with [Docly](https://github.com/damurka/docly-js).

```sh
npm run build:site               # to dist/site; fails on a link that leads nowhere
npm --prefix site run preview    # http://127.0.0.1:4180/
```

- Between pages, link to the file. The build turns that into a link of the site.
- From elsewhere, such as the README, link to the site. The build checks those, too.
- A new page needs a place in `site/nav.mjs`.
- The look is in `site/assets/theme.css`, and the home page in `site/home.md`.
- A change on `main` is published by `.github/workflows/site.yml`.

**Writing a page:** start with what the reader will have done at the end. Then an example that runs, and what it prints. Explain how it works last.
