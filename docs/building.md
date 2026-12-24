# Building from source

**You don't need this to use Jovian.** `npm install @damurka/jovian` brings ready-made programs for the [usual systems](../README.md#install). Build it to work on Jovian itself, or for a system without a package.

## Build it

**1. Get the tools** for your system: [Windows](#windows), [Linux](#linux) or [macOS](#macos), below. Everywhere you need:

- Git, and CMake 3.24 or newer
- a compiler that knows C++23
- Node.js from [nodejs.org](https://nodejs.org), 22.18 or newer
- R, for its headers
- Python and Stata, only to run them

**2. Get vcpkg**, which brings the C++ libraries, and say where it is:

```sh
git clone https://github.com/microsoft/vcpkg
./vcpkg/bootstrap-vcpkg.sh          # Windows: .\vcpkg\bootstrap-vcpkg.bat
export VCPKG_ROOT="$PWD/vcpkg"      # PowerShell: $env:VCPKG_ROOT = "$PWD\vcpkg"
```

**3. Build:**

```sh
git clone https://github.com/damurka/jovian
cd jovian
npm install
npm run build
```

The first time takes long, because vcpkg builds the libraries too. The programs are in `dist/native/Release`, and the TypeScript library in `dist/lib`.

**4. Test it:**

```sh
npm test
```

Then go on with [Development](development.md).

## Windows

Install **Visual Studio 2026** with "Desktop development with C++". It has the compiler, the Windows SDK and CMake. Earlier versions were not tried.

- You don't need Rtools.
- To build in Visual Studio itself, `CMakePresets.json` has presets for Ninja, such as `x64-debug`.

## Linux

On Ubuntu or Debian:

```sh
sudo apt install build-essential cmake ninja-build pkg-config curl zip unzip tar uuid-dev r-base-dev python3-venv
```

- R needs its shared library. The packages of distributions, CRAN and Posit have it.
- For Python sessions with the system's Python, use `PYTHONHOME=/usr`.
- Under WSL, build in WSL's own file system, not under `/mnt/c`.

It is built and tested on Ubuntu 24.04, x64 and arm64.

## macOS

Install Xcode or its command line tools, and R from CRAN. Jovian needs macOS 14 or newer to run.

## Using your own build

Point the library at your build:

```sh
JOVIAN_NATIVE_DIR=/path/to/jovian/dist/native/Release node your-app.js
```

This is also the way on a system without a package, where the library says `jovian: there are no prebuilt kernels for <os>-<cpu>`. The folder needs `themisto` and the kernels you use. On Windows, keep the DLLs beside them.

## Commands

| Command | Does |
|---|---|
| `npm run build` | Builds everything |
| `npm run build:native` | Builds only the C++, after a first full build |
| `npm run build:lib` | Builds only the TypeScript |
| `npm run dev` | Builds the TypeScript again at every change |
| `npm test` | Runs all tests |
| `npm run test:unit` | Runs the quick TypeScript tests, without kernels |
| `npm run test:integration` | Runs the tests with real sessions |
| `npm run format`, `npm run lint` | Formats and checks the code |
| `npm run clean` | Removes `dist/` |
| `npm run playground` | Opens the [playground](guides/playground.md) |

## Environment variables

These matter when you build and test. The ones for using Jovian are in the [README](../README.md#environment-variables).

| Variable | |
|---|---|
| `VCPKG_ROOT` | Where vcpkg is |
| `R_HOME`, `PYTHONHOME`, `STATA_HOME` | What the tests and examples use |
| `R_PATH`, `R_LIBS` | Passed on as `rPath` and `rLibs` by the examples and the playground |
| `JOVIAN_NATIVE_DIR` | Where the programs are, if not in `dist/native/Release` |

## If the build fails

<details>
<summary>CMake can't find <code>nlohmann_json</code>, <code>zeromq</code>, <code>cppzmq</code>, <code>httplib</code> or <code>ixwebsocket</code></summary>

vcpkg is not used. Set `VCPKG_ROOT`, delete `dist/native`, and run `npm run build`.

</details>

<details>
<summary><code>FindR.cmake requires the following variables to be set: R_COMMAND</code></summary>

R is not on your `PATH`. Add it, or pass `-DR_COMMAND=<path to R>` to CMake.

</details>

<details>
<summary><code>R.h: No such file or directory</code></summary>

Install `r-base-dev`. If R keeps its headers in an unusual place, pass `-DCMAKE_CXX_FLAGS=-I<folder of R.h>`.

</details>

<details>
<summary><code>undefined reference to uuid_generate</code></summary>

Install `uuid-dev`.

</details>

<details>
<summary><code>LNK1104: cannot open file '…\themisto.exe'</code></summary>

An earlier `themisto` or kernel still runs, and Windows doesn't overwrite a running program. Find and end it:

```powershell
tasklist | findstr /i "themisto elara carpo callisto"
```

To build while you use Jovian, run it from a copy of `dist/native/Release`, with `JOVIAN_NATIVE_DIR`.

</details>

<details>
<summary>Errors about C++23 or <code>/std:c++latest</code></summary>

Use Visual Studio 2026.

</details>

<details>
<summary><code>ERR_UNKNOWN_FILE_EXTENSION … ".ts"</code></summary>

This Node can't run TypeScript, as with Ubuntu's own package. Use the one from [nodejs.org](https://nodejs.org).

</details>

<details>
<summary>Tests fail after a change in <code>lib/</code></summary>

They test what is in `dist/lib`. Run `npm run build:lib` first.

</details>

<details>
<summary><code>undefined symbol: SETLENGTH</code> from an R package</summary>

The package came from apt and was made for another R. Set `R_LIBS_SITE=/nonexistent`, and install it from CRAN into a library of your own, `R_LIBS_USER`.

</details>
