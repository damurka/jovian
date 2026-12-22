// Installs Python packages into a virtual environment, with pip, in a process of its own -- never in a session's
// kernel, which may have the very packages being replaced loaded. The environment is the caller's: one per application
// and Python version, made (or re-made, for another Python) by ensurePythonEnvironment(). The work is Themisto's
// (native/src/themisto/python_packages.hpp). The functions here run it by itself (`themisto --install`), with no
// supervisor; through the session manager (SessionManager.ensurePythonPackages()) an install that would replace
// packages waits for the sessions using the environment, and new sessions on it wait for the install.
import { spawn } from 'node:child_process';
import { join, resolve } from 'node:path';
import { supervisorExecutable } from './native-paths.js';
import type { WhenInUse } from './r-packages.js';
import { followInstall, type InstallListener } from './supervisor-http.js';

/** What to install: {@link ensurePythonPackages}' request. */
export interface PythonPackageRequest {
    /** An app's folder: its `requirements.txt`, else the dependencies in its `pyproject.toml`, are installed. */
    appDir?: string;
    /** A pip package the app runs from, e.g. `mypkg`. */
    name?: string;
    /** The oldest version of {@link name} that will do. */
    minVersion?: string;
    /** A package index to look in besides PyPI (pip's `--extra-index-url`). */
    index?: string;
    /** Requirements, e.g. `shiny>=1.0`, or `plotly` for a module an app turned out to need. */
    requirements?: readonly string[];
    /** Also bring {@link name} up to the newest version available. Without it nothing is downloaded when every requirement is met. */
    update?: boolean;
}

export interface PythonPackageResult {
    /** The version of {@link PythonPackageRequest.name} installed before, if any. */
    previousVersion?: string;
    version?: string;
    /** Whether pip installed or updated anything. */
    changed: boolean;
    /** The package index could not be reached, but what is installed meets every requirement, so it stays in use. */
    offline?: boolean;
}

/** The name of the error ensurePythonPackages() rejects with when the index can't be reached and what is installed won't do. */
export const PYTHON_PACKAGES_OFFLINE = 'PythonPackagesOffline';

export interface PythonPackageOptions {
    /** The progress lines, for a log. */
    onOutput?: (line: string) => void;
    /** Default 30 minutes. */
    timeoutMs?: number;
    /**
     * SessionManager.ensurePythonPackages(): an install that replaces packages already installed while
     * sessions use the environment -- `wait` for them to end (the default), `defer` (reject with an error named
     * PACKAGES_IN_USE, installing nothing) or `proceed`. Installing only missing packages never waits.
     */
    whenInUse?: WhenInUse;
}

/** The python inside a virtual environment. */
export function venvPython(venvDir: string, platform: string = process.platform): string {
    return platform === 'win32' ? join(venvDir, 'Scripts', 'python.exe') : join(venvDir, 'bin', 'python');
}

/** A virtual environment's site-packages for a Python version (`3.12.10`), where its packages are installed. */
export function venvSitePackages(venvDir: string, version: string, platform: string = process.platform): string {
    const [major, minor] = version.split('.');
    return platform === 'win32' ? join(venvDir, 'Lib', 'site-packages') : join(venvDir, 'lib', `python${major}.${minor}`, 'site-packages');
}

// `themisto --install <what>`: the request on its stdin, the same lines back as from a supervisor.
async function runInstall<Result>(what: string, request: object, listener: InstallListener<never>): Promise<Result> {
    const child = spawn(supervisorExecutable(), ['--install', what], { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
    const failed = new Promise<never>((_resolve, reject) => child.once('error', reject));
    child.stdin.on('error', () => { /* it did not start, or ended: `failed` or its output says so */ });
    child.stdin.end(JSON.stringify(request));
    return Promise.race([followInstall<Result>(child.stdout, listener), failed]);
}

/** @internal A request with its paths made absolute: the supervisor has a working directory of its own. */
export function pythonInstallRequest(request: PythonPackageRequest, options: PythonPackageOptions): object {
    return {
        ...request,
        ...(request.appDir ? { appDir: resolve(request.appDir) } : {}),
        timeoutMs: options.timeoutMs,
        whenInUse: options.whenInUse
    };
}

/**
 * Creates the virtual environment at `venvDir` with the Python whose interpreter is `pythonExecutable` when it is
 * missing, or re-creates it when it was made from another Python (the user installed a different one of the same
 * version, or moved it): a venv only works with the python it came from.
 */
export async function ensurePythonEnvironment(pythonExecutable: string, venvDir: string, onOutput?: (line: string) => void): Promise<void> {
    await runInstall('python-environment', { python: resolve(pythonExecutable), venv: resolve(venvDir) }, { onOutput });
}

/**
 * Installs what a request needs into the virtual environment whose python is `venvPythonExecutable` (see
 * {@link venvPython}) -- never in a session's kernel, which may have the very packages being replaced loaded. Every
 * requirement already met means nothing is downloaded, so it is cheap to run before every launch and works offline
 * once set up. Rejects with pip's explanation when the install fails, and with an error named
 * {@link PYTHON_PACKAGES_OFFLINE} when the index can't be reached and what is installed won't do. It knows nothing of
 * the sessions using the environment: SessionManager.ensurePythonPackages() also waits for them.
 */
export async function ensurePythonPackages(venvPythonExecutable: string, request: PythonPackageRequest, options: PythonPackageOptions = {}): Promise<PythonPackageResult> {
    return runInstall('python', { ...pythonInstallRequest(request, options), python: resolve(venvPythonExecutable) }, { onOutput: options.onOutput });
}
