// What a kernel answers when it is asked how a word may go on. It counts characters, JavaScript counts UTF-16 units:
// the two differ after an emoji.

export interface Completions {
    from: number;
    to: number;
    options: { label: string; type?: string }[];
}

/** More than anyone reads; R alone has thousands of names. */
const MOST = 500;

/** Jupyter's kinds, as the editor calls those it has a sign for. */
const KINDS: Record<string, string> = {
    function: 'function', class: 'class', keyword: 'keyword', module: 'namespace', property: 'property', param: 'property',
    instance: 'variable', statement: 'variable'
};

export const toCharacters = (text: string, units: number): number => [...text.slice(0, units)].length;

export function toUnits(text: string, characters: number): number {
    let units = 0;
    for (const character of text) {
        if (characters-- <= 0) break;
        units += character.length;
    }
    return units;
}

export function completionsOf(text: string, reply: Record<string, unknown>): Completions | undefined {
    const matches = reply.matches;
    if (reply.status === 'error' || !Array.isArray(matches) || matches.length === 0) return undefined;
    const known = (reply.metadata as { _jupyter_types_experimental?: unknown } | undefined)?._jupyter_types_experimental;
    const types = new Map((Array.isArray(known) ? known as { text: string; type: string }[] : []).map((one) => [one.text, KINDS[one.type]]));
    return {
        from: toUnits(text, Number(reply.cursor_start)),
        to: toUnits(text, Number(reply.cursor_end)),
        options: matches.slice(0, MOST).map((match) => {
            const label = String(match);
            const type = types.get(label);
            return type ? { label, type } : { label };
        })
    };
}
