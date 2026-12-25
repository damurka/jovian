// Find and replace, over the texts of all cells.
import type { Cell } from './notebook.ts';

export interface Match {
    cellId: string;
    from: number;
    to: number;
}

/** Where the text is, whatever the size of its letters; in the cells' order. */
export function findAll(cells: readonly Cell[], wanted: string): Match[] {
    if (!wanted) return [];
    // (lower case may be of another length: "İ" is. A pattern finds it where it is)
    const pattern = new RegExp(wanted.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'), 'giu');
    return cells.flatMap(({ id, source }) => [...source.replace(/\r\n?/g, '\n').matchAll(pattern)].map((match) => ({ cellId: id, from: match.index, to: match.index + match[0].length })));
}

/** The texts of the cells in which something is replaced. */
export function replaced(cells: readonly Cell[], matches: readonly Match[], by: string): Map<string, string> {
    const texts = new Map<string, string>();
    // From the end: the places before stay where they are
    for (const { cellId, from, to } of matches.toReversed()) {
        const text = texts.get(cellId) ?? cells.find(({ id }) => id === cellId)!.source.replace(/\r\n?/g, '\n');
        texts.set(cellId, text.slice(0, from) + by + text.slice(to));
    }
    return texts;
}
