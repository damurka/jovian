import { execFile } from 'node:child_process';
import { existsSync } from 'node:fs';
import { posix, win32 } from 'node:path';
import type { EngineOptions } from '../types/index.js';
import { supervisorExecutable } from './native-paths.js';

// The searching is Themisto's (native/src/themisto/runtimes.hpp), the same for every client: `themisto --find <what>`
// prints what is installed and ends. What is here asks it.

/**
 * How an installation was found: the caller's choice (findRuntime()'s `home`), an environment variable (R_HOME,
 * PYTHONHOME, STATA_HOME), PATH, the Windows registry, the Windows `py` launcher, or a usual install folder.
 */
export type RuntimeSource = 'setting' | 'env' | 'path' | 'registry' | 'launcher' | 'folder';

/** One installation of R, Python or Stata found on this machine. */
export interface RuntimeInstallation {
    /** What to pass as rHome / pythonHome / stataHome. */
    home: string;
    /** "4.6.0", "3.12.10", "19" -- when it could be told. */
    version?: string;
    /** A name for people: "R 4.6.0", "Python 3.12", "StataNow 19". */
    label: string;
    /** How it was found. */
    source?: RuntimeSource;
    /**
     * Whether Jovian's kernel can run it. A Python without its shared library (libpython, python3XY.dll) cannot be
     * embedded by the Python kernel; Stata will not start without a licence.
     */
    usable: boolean;
    /** Why it is not usable, for people. */
    problem?: string;
    /** Python only: its interpreter. */
    executable?: string;
    /** Stata only: the editions whose library is installed there, in the order they are tried. */
    editions?: Array<'mp' | 'se' | 'be'>;
    /** Stata only: whether a stata.lic is there (Stata will not start without one). */
    licensed?: boolean;
}

/** An installation findRuntime() chose, and whether it is as new as asked. */
export interface FoundRuntime extends RuntimeInstallation {
    /** Whether its version is at least the `minVersion` asked for (true when none was, or the version is unknown). */
    meetsMinimum: boolean;
}

interface Found {
    installations?: RuntimeInstallation[];
    chosen?: FoundRuntime | null;
    /** 'ark' only. */
    path?: string | null;
    /** 'jupyter' only. */
    kernels?: JupyterKernel[];
}

// In a process of its own and asynchronous: nothing has to be running yet, and starting R and every Python to ask
// their versions never blocks the caller's event loop.
async function find(what: 'r' | 'python' | 'stata' | 'ark' | 'jupyter', { home, minVersion }: RuntimeChoice = {}): Promise<Found> {
    const themisto = supervisorExecutable();
    const args = ['--find', what, ...(home ? [`--home=${home}`] : []), ...(minVersion ? [`--min-version=${minVersion}`] : [])];
    return new Promise((resolve, reject) => {
        execFile(themisto, args, { encoding: 'utf8', timeout: 60_000, windowsHide: true, maxBuffer: 16 << 20 }, (error, stdout, stderr) => {
            if (error) reject(new Error(`Themisto could not look for ${what}: ${stderr.trim() || error.message}`));
            else resolve(JSON.parse(stdout) as Found);
        });
    });
}

/**
 * Every R installation found, the default one first: $R_HOME, what `R RHOME`
 * prints (R on PATH), on Windows the folders R's installer recorded in the
 * registry, then the usual install locations for the platform, newest first.
 * A directory only counts if it has R's base package in it; the same
 * installation reached two ways is listed once.
 */
export async function listRInstallations(): Promise<RuntimeInstallation[]> {
    return (await find('r')).installations ?? [];
}

/**
 * Every Python installation found: $PYTHONHOME, on Windows the `py`
 * launcher's default, the base prefix of `python3` / `python` on PATH,
 * Pythons outside PATH (pyenv, conda, macOS frameworks), then on Windows
 * every other Python the launcher knows. Each is listed once. A Python
 * without its shared library is listed, not usable.
 */
export async function listPythonInstallations(): Promise<RuntimeInstallation[]> {
    return (await find('python')).installations ?? [];
}

/**
 * Every Stata 17+ installation found, best first: in $STATA_HOME, the usual
 * install locations, on Windows where Stata's installer says it is, and on
 * PATH. A directory only counts if it has Stata's shared library in it. Best
 * means: licensed (a stata.lic next to it) before unlicensed, then the
 * newest version, and StataNow before Stata of the same version.
 */
export async function listStataInstallations(): Promise<RuntimeInstallation[]> {
    return (await find('stata')).installations ?? [];
}

/** An installed Jupyter kernel (a kernelspec): what a 'jupyter' session needs to start it. */
export interface JupyterKernel {
    /** Its folder's name, which Jupyter knows it by ("java", ".net-csharp", "julia-1.10", "python3"). */
    name: string;
    /** "Java", ".NET (C#)", "Julia 1.10.4". */
    displayName: string;
    /** The language it runs ("java", "C#", "julia", "python"), as its kernel.json says. */
    language: string;
    /** Its command, "{resource_dir}" filled in and the executable resolved on PATH: what kernelArgv takes. */
    argv: string[];
    /** The environment it adds: what kernelEnv takes. */
    env: Record<string, string>;
    /** How it is interrupted: 'message' (an interrupt_request) or 'signal' (an OS signal, which the supervisor does not send). */
    interruptMode: 'message' | 'signal';
    /** Its kernelspec folder. */
    resourceDir: string;
    /** Whether its executable was found; `problem` says why not. */
    usable: boolean;
    problem?: string;
}

/**
 * Every installed Jupyter kernel -- each kernelspec folder (kernels/<name>/kernel.json) in $JUPYTER_PATH, the user's
 * data folder and the system's, the first of a name winning as in Jupyter -- with its command ready to start:
 * "{resource_dir}" filled in, the executable resolved on PATH. One whose executable can't be found is listed, not
 * usable. Unreadable kernel.json files are skipped.
 */
export async function listJupyterKernels(): Promise<JupyterKernel[]> {
    return (await find('jupyter')).kernels ?? [];
}

/** What findRuntime() is asked for. */
export interface RuntimeChoice {
    /**
     * The installation the user chose (a setting): R's home; Python's installation folder or interpreter; Stata's
     * directory. It is the one returned even when it is too old or not usable -- the caller says why rather than
     * silently using another -- and undefined when it is not an installation of that runtime at all.
     */
    home?: string;
    /** The oldest version wanted ("4.1.0", "3.10"). */
    minVersion?: string;
}

/**
 * The installation of R, Python or Stata to use. With `home`, that one (see RuntimeChoice). Without, the first
 * the list*Installations() function gives that is usable and at least `minVersion`; when none is, the first found
 * (its `usable` / `meetsMinimum` say why it can't be used); undefined when there is none at all.
 */
export async function findRuntime(kind: 'r' | 'python' | 'stata', choice: RuntimeChoice = {}): Promise<FoundRuntime | undefined> {
    return (await find(kind, choice)).chosen ?? undefined;
}

/** The Rscript of an R home (bin/Rscript, or bin/x64 on older Windows R), if there is one. */
export function findRscript(rHome: string, platform: string = process.platform): string | undefined {
    const path = platform === 'win32' ? win32 : posix;
    const name = platform === 'win32' ? 'Rscript.exe' : 'Rscript';
    return [path.join(rHome, 'bin', name), ...(platform === 'win32' ? [path.join(rHome, 'bin', 'x64', name)] : [])].find((p) => existsSync(p));
}

/**
 * R's own libraries other than its base one -- the user library and any site library -- as `.libPaths()` has them
 * in a plain R of that installation (R_LIBS and R_LIBS_USER of this process are not passed on, so it is R's own
 * answer). A caller that puts its own library first lists these after it, so the user's packages stay visible.
 */
export async function readRLibraries(rHome: string): Promise<string[]> {
    const rscript = findRscript(rHome);
    if (!rscript) throw new Error(`There is no Rscript in ${rHome}`);
    const env = { ...process.env };
    delete env.R_LIBS;
    delete env.R_LIBS_USER;
    const output = await new Promise<string>((resolve, reject) => {
        execFile(rscript, ['-e', 'cat(setdiff(normalizePath(.libPaths(), "/"), normalizePath(.Library, "/")), sep = "\\n")'],
            { env, encoding: 'utf8', timeout: 30_000, windowsHide: true }, (error, stdout) => (error ? reject(error) : resolve(stdout)));
    });
    return output.split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
}

/** Where R lives, when the caller did not say: $R_HOME (taken as given), else the first installation found. */
export async function discoverRHome(): Promise<string | undefined> {
    return process.env.R_HOME || (await findRuntime('r'))?.home;
}

/** Which Python to embed, when the caller did not say: $PYTHONHOME (taken as given), else the first usable one, else the first. */
export async function discoverPythonHome(): Promise<string | undefined> {
    return process.env.PYTHONHOME || (await findRuntime('python'))?.home;
}

/** Which Stata to embed, when the caller did not say: $STATA_HOME (taken as given), else the best one found. */
export async function discoverStataHome(): Promise<string | undefined> {
    return process.env.STATA_HOME || (await findRuntime('stata'))?.home;
}

/** The ark executable (Posit's R kernel): $ARK_PATH, else the one bundled with Positron, else ark on PATH. */
export async function discoverArkPath(): Promise<string | undefined> {
    return process.env.ARK_PATH || ((await find('ark')).path ?? undefined);
}

/**
 * The options with every relative path made absolute against `cwd` (the
 * caller's working directory). The kernel process starts in workingDirectory, so a
 * relative rHome / pythonHome / stataHome / ... would otherwise be resolved
 * from there -- or, for workingDirectory itself, from wherever the supervisor
 * happened to start. rLibs and pythonPath are lists (separated like PATH);
 * each entry is resolved.
 */
export function withAbsolutePaths(options: EngineOptions, cwd: string = process.cwd(), platform: string = process.platform): EngineOptions {
    const path = platform === 'win32' ? win32 : posix;
    const single = ['rHome', 'rPath', 'pandocPath', 'pythonHome', 'venvPath', 'stataHome', 'arkPath', 'workingDirectory'] as const;
    const lists = ['rLibs', 'pythonPath'] as const;

    // An absolute path is passed on exactly as written.
    const absolute = (value: string) => (!value || path.isAbsolute(value) ? value : path.resolve(cwd, value));

    const result: EngineOptions = { ...options };
    for (const key of single) {
        const value = options[key];
        if (value) result[key] = absolute(value);
    }
    for (const key of lists) {
        const value = options[key];
        if (value) result[key] = value.split(path.delimiter).map(absolute).join(path.delimiter);
    }
    return result;
}
