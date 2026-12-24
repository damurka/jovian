// Paths on the server ("folder/name.ipynb"), and how the page's address names them: "#/folder/name.ipynb" is a file
// that is open, "#/folder/" the folder on the start page.
import { BASE, escapePath } from './server.ts';

export const messageOf = (error: unknown): string => error instanceof Error ? error.message : String(error);
export const folderOf = (path: string): string => path.includes('/') ? path.slice(0, path.lastIndexOf('/')) : '';
export const nameOf = (path: string): string => path.slice(path.lastIndexOf('/') + 1);
export const joined = (folder: string, name: string): string => folder ? `${folder}/${name}` : name;
export const extensionOf = (path: string): string => /[^.]\.([^.]+)$/.exec(nameOf(path))?.[1]?.toLowerCase() ?? '';
export const isNotebook = (path: string): boolean => extensionOf(path) === 'ipynb';

export const addressOf = (path: string): string => `#/${escapePath(path)}`;
export const addressOfFolder = (path: string): string => path ? `${addressOf(path)}/` : '#/';
/** The file itself, as the server gives it. */
export const urlOf = (path: string): string => new URL(`files/${escapePath(path)}`, BASE).href;

export function pathInAddress(): string {
    try {
        return decodeURIComponent(location.hash.replace(/^#\/?/, ''));
    } catch {
        return '';
    }
}

const KEY = `jovian-recent ${BASE.pathname}`;

/** The files opened last, in this browser. */
export function recentFiles(): string[] {
    try {
        const kept: unknown = JSON.parse(localStorage.getItem(KEY) ?? '[]');
        return Array.isArray(kept) ? kept.filter((one) => typeof one === 'string') : [];
    } catch {
        return [];
    }
}

function keep(paths: string[]): void {
    try {
        localStorage.setItem(KEY, JSON.stringify(paths.slice(0, 6)));
    } catch { /* a browser that keeps nothing */ }
}

export const remember = (path: string): void => keep([path, ...recentFiles().filter((one) => one !== path)]);
/** The file, or everything in the folder, is gone, or is at `to` now. */
export const moveRecent = (path: string, to?: string): void => keep(recentFiles().flatMap((one) => {
    const inside = one === path || one.startsWith(`${path}/`);
    return !inside ? [one] : to === undefined ? [] : [to + one.slice(path.length)];
}));
