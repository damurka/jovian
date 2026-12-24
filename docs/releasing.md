# Releasing

Push a tag, and GitHub builds, tests and publishes Jovian to npm.

```mermaid
flowchart LR
    tag["You push v1.2.3"] --> build["Build<br>on 5 systems"]
    build --> test["Test the builds<br>and the packages"]
    test --> publish["Publish<br>6 packages"]
```

## Cut a release

1. **Merge** everything that is to be in it. `main` takes only pull requests with a green **CI result**.
2. **Test Stata yourself.** GitHub has no licence for it:

   ```bash
   STATA_HOME=<folder> ctest --test-dir dist/native -C Release -R CallistoTest
   STATA_HOME=<folder> npm run test:integration
   ```

3. **Update `CHANGELOG.md`** in a pull request: move what is under *Unreleased* to the new version, with the date.
4. **Tag** the version, and push the tag:

   ```bash
   git tag v1.2.3
   git push origin v1.2.3
   ```

5. **Watch the Release run** on GitHub. It publishes only if every system passed.

The version is nowhere in the repository. It comes from the tag.

**A version to try first**, such as `v1.3.0-rc.1`, goes to npm's `next` tag. `npm install` doesn't pick it by itself.

### If it fails

- **Halfway through publishing:** run it again. What is on npm already is skipped.
- **A fault in the release itself:** fix it, and use a new version. npm never takes the same one twice.
- **npm speaks of staged publishing or 2FA:** in that package's settings on npmjs.com, under **Publishing access**, allow its trusted publisher without approval.

## Try it without publishing

**On GitHub:** Actions → Release → Run workflow. It does everything but publish, and keeps the packages for you to download.

**On your computer**, with your own system in place of `win32-x64`:

```bash
npm run build
node scripts/release.mjs platform --version 0.1.0
node scripts/release.mjs main --version 0.1.0
mkdir -p dist/release/tarballs
(cd dist/release/jovian-win32-x64 && npm pack --pack-destination ../tarballs)
(cd dist/release/jovian && npm pack --pack-destination ../tarballs)
node scripts/release-smoke.mjs --dir dist/release/tarballs --python
```

## What is published

| Package | Has |
|---|---|
| `@damurka/jovian` | The library and the docs. This is what people install |
| `@damurka/jovian-win32-x64` | The programs, the DLLs they need, and the [notebook page](guides/notebook.md) |
| `@damurka/jovian-linux-x64`, `-linux-arm64`, `-darwin-x64`, `-darwin-arm64` | The programs, and the notebook page |

All have the same version. The first one asks npm for the others, and npm takes the one for the computer. The repository's own `package.json` is private and never published.

**What is tested before that**, on every system:

- the library and each kernel, with their own tests;
- real sessions, with the oldest R and Python that are supported and with the newest;
- the packages themselves, installed in an empty project: they have to start a real R and Python.

## Adding a platform

A platform needs an R of its own, and a GitHub machine to test on.

1. Add it to `TARGETS` in `scripts/release.mjs`, and to `SUPPORTED_PLATFORMS` in `lib/session/native-paths.ts`. A test fails if they differ.
2. Add it to the matrix in `.github/workflows/ci.yml`.
3. [Try it without publishing](#try-it-without-publishing), and fix what comes up.
4. [Publish its first version by hand](#the-first-release-is-published-by-hand).

### Platforms that are not supported

- **Windows on ARM.** There is no released R for it yet.
- **32-bit ARM Linux.** GitHub has no machine that runs it.

People there can [build Jovian themselves](building.md#using-your-own-build).

## The first release is published by hand

npm lets GitHub publish a package only when the package exists. So the very first version of each goes from your computer. Download the packages of a Release run, then:

```bash
npm login
npm publish ./damurka-jovian-win32-x64-0.1.0.tgz --access public
npm publish ./damurka-jovian-0.1.0.tgz --access public      # the main one last
```

Then let GitHub do it from now on. On npmjs.com, open the package's **Settings** → **Trusted Publisher**, and give the repository `damurka/jovian` and the workflow `release.yml`.

- No `NPM_TOKEN` is needed. Delete one that is still there.
- If you rename `release.yml`, set this up again.
- The repository must be public for npm to show where a version was built.

## Set up once

**The protection of `main`**, under **Rules** → **Rulesets** on GitHub:

- changes only through a pull request;
- the **CI result** check required, and the branch up to date;
- no force pushes, no deletions.

**Another npm scope?** Change `SCOPE` in `scripts/release.mjs` and `PACKAGE_SCOPE` in `lib/session/native-paths.ts`, then the names in the README, the docs and `release.yml`.

## Things to know

- **Linux:** built on Ubuntu 24.04, so it needs glibc 2.39 or newer.
- **macOS:** made for macOS 14 or newer. The programs are not signed. That is fine through npm, but not inside an `.app` that people download.
- **Windows:** the Visual C++ runtime is in the package. Without it, the kernels end with `0xC0000135` on a clean Windows.
- **The library and the kernels belong together.** Always release both.
