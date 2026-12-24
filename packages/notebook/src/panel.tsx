// What is at the right of a notebook: the kernel's variables, and help on code.
import { useEffect, useRef, useState } from 'react';
import type { Kernel, KernelState } from './kernel.ts';
import type { MimeBundle } from './notebook.ts';
import { Data } from './outputs.tsx';
import { messageOf } from './paths.ts';
import type { TablePage, Variable, Variables } from './server.ts';
import { Dialog, Icon } from './ui.tsx';

/** As many rows as a column is described from. */
const SAMPLE = 1000;
const MOST_COLUMNS = 20;

interface Column {
    name: string;
    says: string;
    /** How high each bar is, of 1. */
    bars?: number[];
}

const short = (value: number): string => Number(value.toPrecision(4)).toLocaleString('en', { maximumSignificantDigits: 4, useGrouping: Math.abs(value) >= 10_000 });

function describe({ columns, rows }: TablePage): Column[] {
    return columns.slice(0, MOST_COLUMNS).map(({ name }, at) => {
        const values = rows.map((row) => row[at]).filter((value) => value !== null && value !== undefined && !/^(NA|NaN|None|nan|<NA>|NaT|\.[a-z]?)?$/.test(String(value)));
        const numbers = values.map(Number);
        const missing = rows.length - values.length;
        const without = missing ? `, ${missing} missing` : '';
        if (!values.length) return { name, says: 'nothing in it' };
        if (numbers.every(Number.isFinite)) {
            const least = numbers.reduce((a, b) => Math.min(a, b));
            const most = numbers.reduce((a, b) => Math.max(a, b));
            const bars = Array<number>(8).fill(0);
            for (const value of numbers) bars[most === least ? 0 : Math.min(7, Math.floor((value - least) / (most - least) * 8))]!++;
            const top = Math.max(...bars);
            return { name, says: (least === most ? short(least) : `${short(least)} to ${short(most)}`) + without, ...(least !== most && { bars: bars.map((count) => count / top) }) };
        }
        const counts = new Map<string, number>();
        for (const value of values) counts.set(String(value), (counts.get(String(value)) ?? 0) + 1);
        const first = [...counts].sort((a, b) => b[1] - a[1]).slice(0, 3).map(([value, count]) => `${value.length > 24 ? `${value.slice(0, 23)}…` : value} (${count})`).join(', ');
        return { name, says: counts.size === values.length && counts.size > 3 ? `${counts.size} different texts${without}` : `${counts.size} different: ${first}${without}` };
    });
}

function Columns({ page }: { page: TablePage }): React.JSX.Element {
    const more = page.columns.length - MOST_COLUMNS;
    return (
        <>
            {describe(page).map(({ name, says, bars }) => (
                <div className="column-of" key={name}>
                    <p><b>{name}</b><span>{says}</span></p>
                    {bars && <div className="bars" aria-hidden="true">{bars.map((height, i) => <i key={i} style={{ height: `${height * 100}%` }} />)}</div>}
                </div>
            ))}
            {more > 0 && <p className="note">And {more} more columns.</p>}
            {page.rowCount > page.rows.length && <p className="note">From the first {page.rows.length.toLocaleString('en')} rows of {page.rowCount.toLocaleString('en')}.</p>}
        </>
    );
}

function saidOf({ type, size, summary }: Variable, column: boolean): string {
    const table = /^(\d+) × (\d+)$/.exec(size);
    if (table) return `${table[1]} row${table[1] === '1' ? '' : 's'}, ${table[2]} column${table[2] === '1' ? '' : 's'}`;
    if (column) return type;
    if (summary && summary.length < 24 && !/^List of|^function/.test(summary)) return summary;
    if (size === '1' || !size) return type;
    // (a model is a list, too, of so many things that nobody counts)
    return summary.startsWith('List of') && type !== 'list' ? type : `${type}, ${size}`;
}

/** One variable, closer: a table's columns, or how the kernel shows it. */
function Details({ kernel, variable, round, dataset, onTable }: {
    kernel: Kernel; variable: Variable; round: number; dataset: boolean; onTable: () => void;
}): React.JSX.Element {
    const { name, table } = variable;
    const [found, setFound] = useState<TablePage | MimeBundle | string>();
    useEffect(() => {
        let current = true;
        (table ? kernel.table(1, SAMPLE, dataset ? { column: name } : { name }) : kernel.help(name, name.length)).then(
            (answer) => current && setFound(answer), (error: unknown) => current && setFound(messageOf(error)));
        return () => void (current = false);
    }, [kernel, name, table, dataset, round]);
    if (found === undefined) return <p className="note">Looking…</p>;
    return (
        <div className="details">
            {typeof found === 'string' ? <p className="note">{found}</p> : 'rowCount' in found ? <Columns page={found as TablePage} /> : <Data data={found as MimeBundle} />}
            {table && <button className="wide" onClick={onTable}>Open as a table</button>}
        </div>
    );
}

const PAGE = 100;
const isNumber = (value: string | number | null | undefined): boolean => value !== '' && Number.isFinite(Number(typeof value === 'string' ? value.replaceAll(',', '') : value ?? NaN));

/** A table's rows, a page at a time. */
function Table({ kernel, name, onClose }: { kernel: Kernel; name: string | undefined; onClose: () => void }): React.JSX.Element {
    const [start, setStart] = useState(1);
    const [page, setPage] = useState<TablePage>();
    const [error, setError] = useState('');
    const place = useRef<HTMLDivElement>(null);
    useEffect(() => {
        let current = true;
        kernel.table(start, PAGE, name === undefined ? {} : { name }).then((answer) => {
            if (!current) return;
            setPage(answer);
            place.current?.scrollTo({ top: 0 });
        }, (why: unknown) => current && setError(messageOf(why)));
        return () => void (current = false);
    }, [kernel, name, start]);
    const last = page ? page.start + page.rows.length - 1 : 0;
    return (
        <Dialog label={name ?? 'The data'} className="table" onClose={onClose}>
            <header>
                <h2>{name ?? 'The data'}</h2>
                {page && <span className="note" role="status">{page.rowCount ? `Rows ${page.start.toLocaleString('en')} to ${last.toLocaleString('en')} of ${page.rowCount.toLocaleString('en')}` : 'No rows'}</span>}
                <span className="space" />
                <button disabled={start <= 1} onClick={() => setStart(Math.max(1, start - PAGE))}>Previous</button>
                <button disabled={!page || last >= page.rowCount} onClick={() => setStart(start + PAGE)}>Next</button>
                <form method="dialog"><button autoFocus>Close</button></form>
            </header>
            {error && <p className="note" role="alert">{error}</p>}
            <div className="grid" ref={place} tabIndex={0}>
                {page && (
                    <table>
                        <thead><tr><th aria-label="Row" />{page.columns.map(({ name: column, type }, j) => <th key={column} scope="col" className={isNumber(page.rows[0]?.[j]) ? 'number' : undefined}>{column}{type && <small>{type}</small>}</th>)}</tr></thead>
                        <tbody>{page.rows.map((row, i) => (
                            <tr key={i}><th scope="row">{page.rowLabels?.[i] ?? page.start + i}</th>{row.map((value, j) => <td key={j} className={isNumber(value) ? 'number' : undefined}>{value ?? '.'}</td>)}</tr>
                        ))}</tbody>
                    </table>
                )}
            </div>
        </Dialog>
    );
}

function VariableList({ kernel, state: { status, round } }: { kernel: Kernel; state: KernelState }): React.JSX.Element {
    /** 'no': there is nobody here that can tell. */
    const [found, setFound] = useState<Variables | 'no'>();
    const [error, setError] = useState('');
    const [picked, setPicked] = useState<string>();
    const [table, setTable] = useState(false);
    const idle = status === 'idle';
    useEffect(() => {
        if (!idle) return;
        let current = true;
        kernel.variables().then((answer) => {
            if (!current) return;
            setFound(answer ?? 'no');
            setError('');
        }, (why: unknown) => current && setError(messageOf(why)));
        return () => void (current = false);
    }, [kernel, idle, round]);
    if (status === 'none' || status === 'ended') return <p className="note">Your variables are listed here once a cell has run.</p>;
    if (error) return <p className="note">{error}</p>;
    if (found === 'no') return <p className="note">This server can't list variables. Themisto can.</p>;
    if (!found) return <p className="note">{idle ? 'Looking…' : 'They are listed when the kernel is free.'}</p>;
    const { list, dataset } = found;
    const variable = list.find(({ name }) => name === picked);
    return (
        <>
            {dataset && <p className="note">{dataset.rows.toLocaleString('en')} observations, {list.length} variables</p>}
            {!list.length && !dataset && <p className="note">There are no variables yet.</p>}
            <ul className="variables">
                {list.map(({ name, type, size, summary }) => (
                    <li key={name}>
                        <button aria-expanded={name === picked} onClick={() => setPicked(name === picked ? undefined : name)} title={summary}>
                            <b>{name}</b><span>{saidOf({ name, type, size, summary, table: false }, dataset !== undefined)}</span>
                        </button>
                    </li>
                ))}
            </ul>
            {variable && <Details key={variable.name} kernel={kernel} variable={variable} round={round} dataset={dataset !== undefined} onTable={() => setTable(true)} />}
            {table && variable && <Table kernel={kernel} name={dataset ? undefined : variable.name} onClose={() => setTable(false)} />}
        </>
    );
}

export type PanelTab = 'variables' | 'help';
export function Panel({ kernel, state, help, tab, setTab, onClose }: {
    kernel: Kernel; state: KernelState; help: MimeBundle | string | undefined; tab: PanelTab; setTab: (tab: PanelTab) => void; onClose: () => void;
}): React.JSX.Element {
    return (
        <aside className="panel" aria-label={tab === 'help' ? 'Help' : 'Variables'}>
            <div className="tabs">
                <button aria-pressed={tab === 'variables'} onClick={() => setTab('variables')}>Variables</button>
                <button aria-pressed={tab === 'help'} onClick={() => setTab('help')}>Help</button>
                <button className="close" onClick={onClose} title="Close" aria-label="Close this side"><Icon name="close" /></button>
            </div>
            {tab === 'variables' ? <VariableList kernel={kernel} state={state} />
                : <div className="help" role="status">{help === undefined ? <p className="note">Put the cursor on a name in your code, and press Shift+Tab.</p>
                    : typeof help === 'string' ? <p>{help}</p> : <Data data={help} />}</div>}
        </aside>
    );
}
