// The page's parts that need no browser. (npm --prefix packages/notebook test)
import { test } from 'node:test';
import * as assert from 'node:assert';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { gzipSync } from 'node:zlib';
import { decodeMessage, type KernelMessage } from '../src/connection.ts';
import { endOfInlineMath, renderMarkdown } from '../src/markdown.ts';
import { completionsOf, toCharacters, toUnits } from '../src/completion.ts';
import { findAll, replaced } from '../src/find.ts';
import { foldedCells, headingsOf, kernelFor, MOST_TEXT, Notebook as Opened, tracebackText } from '../src/notebook.ts';
import { colored, settle } from '../src/terminal.ts';

const message = (type: string, content: Record<string, unknown>, parent = 'm1'): KernelMessage =>
    ({ header: { msg_id: 'x', msg_type: type }, parent_header: { msg_id: parent }, content });
// The page's ids go on counting: here each notebook's cells are cell-0, cell-1 …
class Notebook extends Opened {
    constructor(json: unknown) {
        super(json);
        const cells = this.current().map((cell, i) => ({ ...cell, id: `cell-${i}` }));
        (this as unknown as { cells: typeof cells }).cells = cells;
    }
}
const notebook = (...sources: string[]): Notebook =>
    new Notebook({ nbformat: 4, metadata: {}, cells: sources.map((source) => ({ cell_type: 'code', source, outputs: [], execution_count: null })) });

test('a notebook is read, its texts as lines or in one piece', () => {
    const read = new Notebook({
        nbformat: 4,
        metadata: { kernelspec: { name: 'ir', display_name: 'R', language: 'R' } },
        cells: [
            { cell_type: 'markdown', source: ['# a\n', 'b'] },
            {
                cell_type: 'code', source: '1', execution_count: 3, outputs: [
                    { output_type: 'stream', name: 'stdout', text: ['x\n', 'y'] },
                    { output_type: 'execute_result', data: { 'text/plain': ['1', '2'], 'application/json': [1, 2] } },
                    { output_type: 'something new' }
                ]
            }
        ]
    });
    const [text, code] = read.current();
    assert.strictEqual(text!.source, '# a\nb');
    assert.strictEqual(code!.count, 3);
    assert.deepStrictEqual(code!.outputs, [{ type: 'stream', name: 'stdout', text: 'x\ny' }, { type: 'data', data: { 'text/plain': '12', 'application/json': [1, 2] }, count: null },
        { type: 'other', raw: { output_type: 'something new' } }]);
    assert.strictEqual(read.language, 'R');
    assert.throws(() => new Notebook({ nbformat: 3, worksheets: [] }), /old format/);
    for (const other of [{}, null, [], 'text']) assert.throws(() => new Notebook(other), /not a notebook/);
});

test('a cell runs: output comes together, and it is done with both the reply and the idle state, in any order', () => {
    for (const order of [['execute_reply', 'status'], ['status', 'execute_reply']]) {
        const open = notebook('1', '2');
        open.sent('cell-0', 'm1');
        assert.strictEqual(open.current()[0]!.state, 'waiting');
        open.receive(message('status', { execution_state: 'busy' }));
        open.receive(message('execute_input', { execution_count: 7 }));
        assert.strictEqual(open.current()[0]!.state, 'running');
        const other = open.current()[1];
        open.receive(message('stream', { name: 'stdout', text: 'a' }));
        open.receive(message('stream', { name: 'stdout', text: 'b' }));
        open.receive(message('stream', { name: 'stderr', text: 'c' }));
        open.receive(message('stream', { name: 'stdout', text: 'someone else' }, 'not ours'));
        assert.strictEqual(open.current()[1], other, 'the other cells are not drawn again');
        for (const type of order) {
            assert.strictEqual(open.current()[0]!.state, 'running');
            open.receive(message(type, type === 'status' ? { execution_state: 'idle' } : { status: 'ok', execution_count: 7 }));
        }
        assert.strictEqual(open.current()[0]!.state, 'idle');
        assert.strictEqual(open.current()[0]!.count, 7);
        assert.deepStrictEqual(open.current()[0]!.outputs, [{ type: 'stream', name: 'stdout', text: 'ab' }, { type: 'stream', name: 'stderr', text: 'c' }]);
    }
});

test('clear_output, and displays that are updated', () => {
    const open = notebook('1', '2');
    open.sent('cell-0', 'm1');
    open.receive(message('stream', { name: 'stdout', text: '1%' }));
    open.receive(message('clear_output', { wait: true }));
    assert.strictEqual(open.current()[0]!.outputs.length, 1);
    open.receive(message('display_data', { data: { 'text/plain': 'old' }, transient: { display_id: 'd' } }));
    assert.strictEqual(open.current()[0]!.outputs.length, 1);
    open.sent('cell-1', 'm2');
    open.receive(message('update_display_data', { data: { 'text/plain': 'new' }, transient: { display_id: 'd' } }, 'm2'));
    assert.deepStrictEqual(open.current()[0]!.outputs, [{ type: 'data', data: { 'text/plain': 'new' }, displayId: 'd' }]);
    open.receive(message('clear_output', { wait: false }));
    assert.deepStrictEqual(open.current()[0]!.outputs, []);
});

test('a cell that runs again belongs to the new run; a kernel that is gone leaves none waiting', () => {
    const open = notebook('1', '2');
    open.sent('cell-0', 'm1');
    open.sent('cell-0', 'm2');
    open.receive(message('stream', { name: 'stdout', text: 'late' }, 'm1'));
    assert.deepStrictEqual(open.current()[0]!.outputs, []);
    open.sent('cell-1', 'm3');
    open.forget(['m2']);
    assert.deepStrictEqual(open.current().map(({ state }) => state), ['idle', 'waiting']);
    open.forget();
    assert.deepStrictEqual(open.current().map(({ state }) => state), ['idle', 'idle']);
});

test('after an error: what was not run is not waited for, and the error is told as it was written', () => {
    const open = notebook('1', '2');
    open.sent('cell-0', 'm1');
    open.sent('cell-1', 'm2');
    open.receive(message('error', { ename: 'E', evalue: 'v', traceback: ['one\n', 'two'] }));
    open.receive(message('execute_reply', { status: 'aborted' }, 'm2'));
    assert.deepStrictEqual(open.current().map(({ state, count }) => [state, count]), [['waiting', null], ['idle', null]]);
    assert.deepStrictEqual(open.current()[0]!.outputs, [{ type: 'error', name: 'E', value: 'v', traceback: ['one\n', 'two'] }]);
    assert.strictEqual(tracebackText(open.current()[0]!.outputs[0] as Parameters<typeof tracebackText>[0]), 'one\ntwo');
});

test('a file is written back as it was read, with what the page does not know', () => {
    const file = {
        nbformat: 4, nbformat_minor: 5, extra: { ours: 'not' },
        metadata: { kernelspec: { name: 'ir', display_name: 'R', language: 'R' }, language_info: { name: 'R', version: '4.5' }, widgets: { a: 1 } },
        cells: [
            { cell_type: 'markdown', id: 'a1', metadata: { tags: ['x'] }, source: ['# a\n', 'b'], attachments: { 'p.png': { 'image/png': 'AAAA' } } },
            {
                cell_type: 'code', id: 'b2', metadata: { collapsed: true }, source: ['1\n', '\n'], execution_count: 3, outputs: [
                    { output_type: 'stream', name: 'stdout', text: ['x\n', 'y'] },
                    { output_type: 'execute_result', execution_count: 3, data: { 'text/plain': ['1\n', '2'], 'image/png': 'AA\n', 'application/json': [1, 2] }, metadata: { 'image/png': { width: 3 } } },
                    { output_type: 'display_data', data: { 'image/svg+xml': ['<svg>\n', '</svg>'] }, metadata: {} },
                    { output_type: 'error', ename: 'E', evalue: 'v', traceback: ['one\ntwo', 'three\n'] },
                    { output_type: 'something new', value: [1] }
                ]
            },
            { cell_type: 'raw', id: 'c3', metadata: {}, source: [] }
        ]
    };
    const open = new Notebook(structuredClone(file));
    assert.deepStrictEqual(open.toFile(), file);
    assert.strictEqual(open.unsaved(), false);
    // an older one gets no ids
    const { id: _, ...cell } = file.cells[2]!;
    const older = { ...file, nbformat_minor: 4, cells: [cell] };
    const read = new Notebook(structuredClone(older));
    assert.deepStrictEqual(read.toFile(), older);
    read.add('code', 0);
    assert.ok(!('id' in (read.toFile().cells as object[])[0]!));
});

test('cells are added, moved, changed and deleted, and a deleted one comes back', () => {
    const open = notebook('1', '2', '3');
    const sources = (): string => open.current().map(({ source }) => source).join();
    const id = open.add('markdown', 1);
    open.edit(id, 'new');
    assert.strictEqual(sources(), '1,new,2,3');
    open.move(id, 1);
    assert.strictEqual(sources(), '1,2,new,3');
    open.move('cell-0', -1);
    assert.strictEqual(sources(), '1,2,new,3');
    open.sent('cell-1', 'm1');
    open.remove('cell-1');
    open.remove('cell-2');
    assert.strictEqual(sources(), '1,new');
    open.receive(message('stream', { name: 'stdout', text: 'late' }));
    open.receive(message('status', { execution_state: 'idle' }));
    open.receive(message('execute_reply', { status: 'ok', execution_count: 1 }));
    open.undo();
    open.undo();
    assert.strictEqual(sources(), '1,2,new,3');
    assert.strictEqual(open.current()[1]!.state, 'idle', 'its run is over');
    open.setType(id, 'code');
    assert.strictEqual(open.current()[2]!.type, 'code');
    const ids = (new Set((new Notebook({ ...open.toFile(), nbformat_minor: 5 }).toFile().cells as { id: string }[]).map((one) => one.id)));
    assert.strictEqual(ids.size, 4);
});

test('split, merged and pasted; each undone and done again, with what was written since', () => {
    const open = notebook('a <- 1\nb <- 2', '3');
    const sources = (): string[] => open.current().map(({ source }) => source);
    open.split('cell-0', 7);
    assert.deepStrictEqual(sources(), ['a <- 1', 'b <- 2', '3']);
    assert.strictEqual(open.current()[1]!.id, 'cell-0', 'the lower one has the output');
    open.edit('cell-1', '33');
    assert.strictEqual(open.undo(), 'cell-0');
    assert.deepStrictEqual(sources(), ['a <- 1\nb <- 2', '33'], 'what was written elsewhere stays');
    open.redo();
    assert.deepStrictEqual(sources(), ['a <- 1', 'b <- 2', '33']);
    open.merge(open.current()[0]!.id);
    assert.deepStrictEqual(sources(), ['a <- 1\nb <- 2', '33']);
    const copied = [open.current()[1]!];
    open.edit('cell-1', '4');
    open.paste(copied, 0);
    assert.deepStrictEqual(sources(), ['33', 'a <- 1\nb <- 2', '4']);
    assert.strictEqual(new Set((open.toFile().cells as { id?: string }[]).map(({ id }, i) => id ?? i)).size, 3);
    open.setType('cell-1', 'markdown');
    open.edit('cell-1', '# four');
    open.undo();
    assert.strictEqual(open.current()[2]!.type, 'code');
    assert.strictEqual(open.current()[2]!.source, '# four', 'its kind goes back, and not its text');
    while (open.canUndo()) open.undo();
    assert.strictEqual(sources().length, 2);
    assert.strictEqual(open.undo(), undefined);
    // Something new: what was undone can't be done again
    open.add('code', 0);
    assert.strictEqual(open.canRedo(), false);
});

test('a run that goes on is not lost, or shown as going on for ever, by undoing', () => {
    const open = notebook('1', '2');
    open.sent('cell-0', 'm1');
    open.remove('cell-0');
    open.undo();
    assert.strictEqual(open.current()[0]!.state, 'waiting');
    open.receive(message('status', { execution_state: 'idle' }));
    open.receive(message('execute_reply', { status: 'ok', execution_count: 1 }));
    assert.strictEqual(open.current()[0]!.state, 'idle');
});

test('headings, and what is folded into them', () => {
    const open = new Notebook({ nbformat: 4, metadata: {}, cells: [
        ['markdown', '# One **two** [three](x)\n```\n# no heading\n```\n## Four ##'], ['code', '# no heading'], ['markdown', '## Five'], ['code', '6'], ['markdown', '# Seven'], ['code', '8']
    ].map(([cell_type, source]) => ({ cell_type, source, metadata: {}, ...(cell_type === 'code' && { outputs: [], execution_count: null }) })) });
    assert.deepStrictEqual(open.current().flatMap(headingsOf).map(({ level, text }) => [level, text]), [[1, 'One two three'], [2, 'Four'], [2, 'Five'], [1, 'Seven']]);
    open.fold('cell-2', true);
    assert.deepStrictEqual([...foldedCells(open.current())], [['cell-3', 'cell-2']]);
    open.fold('cell-0', true);
    assert.deepStrictEqual([...foldedCells(open.current()).keys()], ['cell-1', 'cell-2', 'cell-3']);
    open.fold('cell-0', false);
    assert.strictEqual(foldedCells(open.current()).size, 1);
});

test('hidden code and outputs are in the file, as Jupyter writes them', () => {
    const open = notebook('1');
    open.hide('source', true, new Set(['cell-0']));
    open.hide('outputs', true, new Set(['cell-0']));
    const metadata = (): unknown => (open.toFile().cells as { metadata: unknown }[])[0]!.metadata;
    assert.deepStrictEqual(metadata(), { jupyter: { source_hidden: true, outputs_hidden: true } });
    open.hide('source', false, new Set(['cell-0']));
    open.hide('outputs', false, new Set(['cell-0']));
    assert.deepStrictEqual(metadata(), {});
});

test('found in all cells, and replaced', () => {
    const open = notebook('Cars; cars', 'x', 'a.b cars');
    const found = findAll(open.current(), 'cars');
    assert.deepStrictEqual(found.map(({ cellId, from }) => [cellId, from]), [['cell-0', 0], ['cell-0', 6], ['cell-2', 4]]);
    assert.strictEqual(findAll(open.current(), 'a.b').length, 1);
    assert.strictEqual(findAll(open.current(), '.').length, 1, 'a dot is a dot');
    open.rewrite(replaced(open.current(), found, '$& carts'));
    assert.deepStrictEqual(open.current().map(({ source }) => source), ['$& carts; $& carts', 'x', 'a.b $& carts']);
    open.undo();
    assert.strictEqual(open.current()[0]!.source, 'Cars; cars');
});

test('what is saved, and what changes while it is', () => {
    const open = notebook('1');
    open.edit('cell-0', '2');
    assert.strictEqual(open.unsaved(), true);
    let done = open.saving();
    done();
    assert.strictEqual(open.unsaved(), false);
    open.edit('cell-0', '3');
    done = open.saving();
    open.edit('cell-0', '4');
    done();
    assert.strictEqual(open.unsaved(), true);
    open.saving()();
    open.setKernel({ name: 'jovian-r', displayName: 'R (Jovian)', language: 'R' });
    assert.strictEqual(open.unsaved(), true);
    assert.deepStrictEqual(open.toFile().metadata, { kernelspec: { name: 'jovian-r', display_name: 'R (Jovian)', language: 'R' }, language_info: { name: 'R' } });
});

test('of endless output the end is kept', () => {
    const open = notebook('1');
    open.sent('cell-0', 'm1');
    for (let i = 0; i < 4; i++) open.receive(message('stream', { name: 'stdout', text: String(i).repeat(MOST_TEXT / 2) }));
    const [output] = open.current()[0]!.outputs;
    assert.ok(output?.type === 'stream' && output.cut && output.text.length === MOST_TEXT && output.text.endsWith('3'));
});

test('the kernel: by its name, else its language', () => {
    const specs = [{ name: 'jovian-r', language: 'R' }, { name: 'python3', language: 'python' }];
    assert.strictEqual(kernelFor({ kernelName: 'python3', language: 'R' }, specs)?.name, 'python3');
    assert.strictEqual(kernelFor({ kernelName: 'ir', language: 'r' }, specs)?.name, 'jovian-r');
    assert.strictEqual(kernelFor({ kernelName: 'julia', language: 'julia' }, specs), undefined);
    assert.strictEqual(kernelFor({}, specs), undefined);
});

test('what code asks for is asked in its cell, and the answer stays with the output', () => {
    const open = notebook('1');
    open.sent('cell-0', 'm1');
    const saved = open.unsaved;
    open.saving()();
    open.receive(message('input_request', { prompt: 'Name: ', password: false }));
    assert.strictEqual(open.current()[0]!.question?.prompt, 'Name: ');
    assert.strictEqual(saved(), false, 'a question is nothing to save');
    assert.strictEqual(open.answered('cell-0', 'Ada')?.header.msg_type, 'input_request');
    assert.strictEqual(open.answered('cell-0', 'again'), undefined);
    open.receive(message('input_request', { prompt: 'Password: ', password: true }));
    open.answered('cell-0', 'secret');
    assert.deepStrictEqual(open.current()[0]!.outputs, [{ type: 'stream', name: 'stdout', text: 'Name: Ada\nPassword: ········\n' }]);
    open.receive(message('input_request', { prompt: 'Never answered' }));
    open.forget();
    assert.strictEqual(open.current()[0]!.question, undefined);
});

test('completions, at places counted in characters', () => {
    const code = 'x = "😀"; pri';
    assert.strictEqual(toCharacters(code, code.length), 12);
    assert.strictEqual(toUnits(code, 9), 10);
    assert.deepStrictEqual(completionsOf(code, {
        status: 'ok', matches: ['print', 'private'], cursor_start: 9, cursor_end: 12,
        metadata: { _jupyter_types_experimental: [{ text: 'print', type: 'function' }, { text: 'private', type: '<unknown>' }] }
    }), { from: 10, to: 13, options: [{ label: 'print', type: 'function' }, { label: 'private' }] });
    assert.strictEqual(completionsOf(code, { status: 'ok', matches: [], cursor_start: 0, cursor_end: 0 }), undefined);
    assert.strictEqual(completionsOf(code, { status: 'error' }), undefined);
});

test('messages with buffers', () => {
    const text = new TextEncoder().encode(JSON.stringify(message('stream', { text: 'é' })));
    for (const extra of [0, 5]) {
        const head = extra ? 12 : 8;
        const bytes = new Uint8Array(head + text.length + extra);
        const view = new DataView(bytes.buffer);
        view.setUint32(0, extra ? 2 : 1);
        view.setUint32(4, head);
        if (extra) view.setUint32(8, head + text.length);
        bytes.set(text, head);
        assert.strictEqual(decodeMessage(bytes.buffer).content.text, 'é');
    }
});

test('text for a terminal: progress bars and colours', () => {
    assert.strictEqual(settle('10%\r 50%\r100%\ndone\r\n'), '100%\ndone\n');
    assert.strictEqual(settle('abc\rx'), 'xbc');
    assert.strictEqual(settle('ab\bc'), 'ac');
    const over = colored(settle('\x1b[31mab\x1b[0m\r\x1b[32mc\x1b[0m\nd'));
    assert.deepStrictEqual(over, [{ text: 'c', classes: 'fg2' }, { text: 'b', classes: 'fg1' }, { text: '\nd', classes: '' }]);
    assert.deepStrictEqual(colored('a\x1b[1;31mb\x1b[0mc'), [{ text: 'a', classes: '' }, { text: 'b', classes: 'bold fg1' }, { text: 'c', classes: '' }]);
    assert.deepStrictEqual(colored('\x1b[38;5;196ma\x1b[48;2;1;2;3mb'), [
        { text: 'a', classes: '', color: 'rgb(255,0,0)' }, { text: 'b', classes: '', color: 'rgb(255,0,0)', background: 'rgb(1,2,3)' }]);
    assert.deepStrictEqual(colored('\x1b[2K\x1b]0;title\x07a\x1b[94mb').map(({ text, classes }) => text + classes), ['a', 'bfg12']);
});

test('Markdown holds no HTML of the notebook\'s, and no address that runs a script', () => {
    const html = renderMarkdown('<img src=x onerror=alert(1)>\n\n<script>alert(1)</script>\n\n[a](javascript:alert(1)) [b](https://example.com)');
    assert.ok(!/<(img|script)/.test(html), html);
    assert.ok(!html.includes('href="javascript'), html);
    assert.match(html, /<a href="https:\/\/example.com" target="_blank" rel="noopener noreferrer">/);
    assert.match(renderMarkdown('![x](a.png)', (source) => `files/${source}`), /src="files\/a.png"/);
    assert.ok(!renderMarkdown('$<img src=x onerror=alert(1)>$').includes('<img'));
});

test('maths', () => {
    assert.strictEqual(endOfInlineMath('$x$', 0), 2);
    assert.strictEqual(endOfInlineMath('$5 and $6', 0), -1);
    assert.strictEqual(endOfInlineMath('$a \\$ b$', 0), 7);
    assert.match(renderMarkdown('$a_1 * b_2 * c$'), /<code>a_1 \* b_2 \* c<\/code>/);
    assert.match(renderMarkdown('text\n$$\na\n\n- b\n$$\nmore'), /<code>\na\n\n- b\n<\/code>/);
    assert.match(renderMarkdown('\\begin{align}\na &= b\n\\end{align}'), /<code>\\begin\{align\}/);
});

const built = join(import.meta.dirname, '..', '..', '..', 'dist', 'notebook');
test('the licences go with what was built', { skip: !existsSync(built) && 'not built' }, () => {
    const text = readFileSync(join(built, 'licenses.txt'), 'utf8');
    for (const name of ['react-dom', '@codemirror/view', '@lezer/common', 'markdown-it', 'entities', 'katex']) {
        assert.match(text, new RegExp(`^${name} \\d.*\\)$`, 'm'));
    }
});

test('what a browser loads stays small', { skip: !existsSync(built) && 'not built' }, () => {
    const sizes = readdirSync(join(built, 'assets')).filter((name) => /\.(js|css)$/.test(name))
        .map((name) => ({ name, size: gzipSync(readFileSync(join(built, 'assets', name))).length }));
    const first = sizes.filter(({ name }) => !name.startsWith('katex')).reduce((sum, { size }) => sum + size, 0);
    assert.ok(first < 330_000, `${first} bytes, compressed, before a notebook opens`);
    assert.ok(sizes.reduce((sum, { size }) => sum + size, 0) < 500_000);
});
