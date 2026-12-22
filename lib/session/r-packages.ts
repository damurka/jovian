// Installing or updating an R package and what its dependency tree needs: what SessionManager.ensureRPackage() takes and
// gives. The work is the supervisor's (native/src/themisto/r_packages.hpp): it runs hera's .jv.pkg.ensure()
// (packages/hera/R/packages-ensure.R) in a packages session of its own, never in a user's, and knows every session on
// the library: an install that replaces packages waits for those using them, and new sessions wait for the install.
// What an application decides -- the oldest R it supports, which library its packages go into -- it passes in.

/** What to install: SessionManager.ensureRPackage()'s request. */
export interface EnsureRPackageRequest {
    name: string;
    /** The oldest version that will do; installed or updated when what is there is older. */
    minVersion?: string;
    /** Repositories to look in before CRAN, e.g. an r-universe (`https://<owner>.r-universe.dev`). */
    repos?: readonly string[];
    /**
     * Also bring the package, and the dependencies that come from `repos`, up to the newest version available.
     * Without it nothing is downloaded when `minVersion` is already met.
     */
    update?: boolean;
    /**
     * Also install the suggested packages of the packages from `repos` (what their code uses when it is there).
     * Default true. Without them a fresh install finishes much sooner, so they can be left for a second run.
     */
    optional?: boolean;
}

/**
 * How far an install has got. `waiting`: another process is installing into the same library; `checking`: looking
 * in the repos for what is needed; `downloading` the `total` packages; `installing` them, `done` so far;
 * `retrying` downloads that broke off.
 */
export interface RPackageProgress {
    phase: 'waiting' | 'checking' | 'downloading' | 'installing' | 'retrying';
    done?: number;
    total?: number;
    /** The package being installed, or the last one installed. */
    current?: string;
    /** While `downloading` or `retrying`: how much of the packages has arrived so far, in bytes. */
    bytes?: number;
}

export interface RPackageResult {
    /** The version installed before, if any. */
    previousVersion?: string;
    /** The version installed now. */
    version?: string;
    /** The packages this run installed or updated. */
    installed: string[];
    /** A repo could not be reached and what is installed was kept, unchecked against the repos. */
    offline: boolean;
}

/** The name of the error ensureRPackage() rejects with when the repos can't be reached and what is installed won't do. */
export const R_PACKAGES_OFFLINE = 'RPackagesOffline';

/**
 * The name of the error an install rejects with, `whenInUse: 'defer'`, when it would replace packages sessions have
 * loaded; nothing was installed. Its `sessions` are their ids. (Python's installs reject with the same name.)
 */
export const PACKAGES_IN_USE = 'PackagesInUse';

/**
 * What an install that would replace packages does while sessions have them loaded (on Windows a
 * loaded package's files can't be replaced): `wait` until they end (the default), `defer` -- reject with an error
 * named {@link PACKAGES_IN_USE}, installing nothing, for the caller to try again later -- or `proceed` regardless.
 */
export type WhenInUse = 'wait' | 'defer' | 'proceed';

export interface EnsureRPackageOptions {
    /** The R installation. */
    rHome: string;
    /**
     * The libraries R sees, in order (R_LIBS): packages are installed into the first. Without, R's own
     * (.libPaths()[1], usually the user library).
     */
    libraries?: readonly string[];
    /** The oldest R the packages may be installed for; an older R fails with a message saying so. */
    minRVersion?: string;
    /**
     * A DESCRIPTION field (e.g. "Config/myapp/onDemand") in which a package from `repos` names suggested packages
     * to leave out: ones its users install only when they ask for the feature that needs them.
     */
    onDemandField?: string;
    /** The install's progress lines, for a log. */
    onOutput?: (line: string) => void;
    /** How far the install has got, for people. */
    onProgress?: (progress: RPackageProgress) => void;
    /** Default 30 minutes. */
    timeoutMs?: number;
    /**
     * An install that replaces packages already installed, while other sessions of the supervisor on the library have
     * them loaded (a session running code counts: it may load anything): see {@link WhenInUse}. Installing only missing
     * packages never waits.
     */
    whenInUse?: WhenInUse;
}
