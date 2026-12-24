// Light or dark: as the system has it, until the reader chooses. The colours themselves are in style.css.
import { useSyncExternalStore } from 'react';

export type Theme = 'system' | 'light' | 'dark';

const KEY = 'jovian-theme';
const system = matchMedia('(prefers-color-scheme: dark)');
const listeners = new Set<() => void>();
let chosen: Theme = 'system';

function show(): void {
    document.documentElement.dataset.theme = chosen;
    for (const listener of listeners) listener();
}

try {
    const kept = localStorage.getItem(KEY);
    if (kept === 'light' || kept === 'dark') chosen = kept;
} catch { /* a browser that keeps nothing */ }
show();
system.addEventListener('change', show);

function subscribe(listener: () => void): () => void {
    listeners.add(listener);
    return () => void listeners.delete(listener);
}

export function setTheme(theme: Theme): void {
    chosen = theme;
    try {
        localStorage.setItem(KEY, theme);
    } catch { /* then for as long as the page is open */ }
    show();
}

export const useTheme = (): Theme => useSyncExternalStore(subscribe, () => chosen);
export const useDark = (): boolean => useSyncExternalStore(subscribe, () => chosen === 'system' ? system.matches : chosen === 'dark');
