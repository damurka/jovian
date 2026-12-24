// What a cell printed, drew and complained about.
import { memo, useEffect, useMemo, useRef, useState } from 'react';
import { hasMath, loadKatex, renderLatex, renderMarkdown } from './markdown.ts';
import { type MimeBundle, type Output, tracebackText } from './notebook.ts';
import { colored, settle } from './terminal.ts';
import { useDark } from './theme.ts';

function Terminal({ text, error }: { text: string; error?: boolean }): React.JSX.Element {
    const spans = useMemo(() => colored(settle(text)), [text]);
    return (
        <pre className={error ? 'terminal error' : 'terminal'}>
            {spans.map((span, i) => span.classes || span.color || span.background
                ? <span key={i} className={span.classes || undefined} style={{ color: span.color, backgroundColor: span.background }}>{span.text}</span>
                : span.text)}
        </pre>
    );
}

/**
 * HTML from a kernel, which may hold any script -- the notebook may be someone else's. The frame's `sandbox`, without
 * allow-same-origin, makes it a stranger to this server: it can neither read this page nor use the reader's login.
 */
function Frame({ html }: { html: string }): React.JSX.Element {
    const frame = useRef<HTMLIFrameElement>(null);
    const [height, setHeight] = useState(24);
    const dark = useDark();
    useEffect(() => frame.current?.contentWindow?.postMessage({ dark }, '*'), [dark]);
    useEffect(() => {
        const listen = (event: MessageEvent<{ height?: unknown } | null>): void => {
            if (event.source !== frame.current?.contentWindow || typeof event.data?.height !== 'number') return;
            setHeight(Math.min(Math.max(event.data.height, 16), 20_000));
        };
        addEventListener('message', listen);
        return () => removeEventListener('message', listen);
    }, []);
    return (
        <iframe
            key={html} ref={frame} src="frame.html" title="Output" sandbox="allow-scripts allow-popups allow-popups-to-escape-sandbox" style={{ height }}
            onLoad={() => frame.current?.contentWindow?.postMessage({ html, dark }, '*')}
        />
    );
}

/** Markdown or LaTeX as HTML of our own making; again once KaTeX is there, when it needs it. */
export function Rendered({ text, render }: { text: string; render: (text: string) => string }): React.JSX.Element {
    const [ready, setReady] = useState(false);
    const math = hasMath(text) || render === renderLatex;
    useEffect(() => {
        if (math) loadKatex().then(() => setReady(true), () => undefined); // (without it, the formulas stay as written)
    }, [math]);
    const html = useMemo(() => render(text), [text, render, ready]);
    return <div className="markdown" dangerouslySetInnerHTML={{ __html: html }} />;
}

const markdownOutput = (text: string): string => renderMarkdown(text);

/** The richest form we can show. */
export function Data({ data }: { data: MimeBundle }): React.JSX.Element | null {
    const text = (type: string): string | undefined => typeof data[type] === 'string' ? data[type] : undefined;
    const html = text('text/html');
    if (html !== undefined) return <Frame html={html} />;
    const description = text('text/plain') ?? 'Output';
    // (an SVG, too: in a picture, no script runs)
    const picture = pictureOf({ type: 'data', data });
    if (picture !== undefined) return <img src={picture} alt={description} />;
    const markdown = text('text/markdown');
    if (markdown !== undefined) return <Rendered text={markdown} render={markdownOutput} />;
    const latex = text('text/latex');
    if (latex !== undefined) return <Rendered text={latex} render={renderLatex} />;
    const plain = text('text/plain');
    if (plain !== undefined) return <Terminal text={plain} />;
    if (data['application/json'] !== undefined) return <Terminal text={JSON.stringify(data['application/json'], null, 2)} />;
    const kinds = Object.keys(data);
    return kinds.length > 0 ? <p className="note">This page can't show this output ({kinds.join(', ')}).</p> : null;
}

/** Where an error came from is shown at once when it is short. */
function Failure({ output }: { output: Output & { type: 'error' } }): React.JSX.Element {
    const text = tracebackText(output);
    const long = text.split('\n').length > 14;
    const [whole, setWhole] = useState(false);
    return (
        <div className="failure" role="group" aria-label="Error">
            {long && <Terminal text={`${output.name}: ${output.value}`} />}
            {(!long || whole) && <Terminal text={text} />}
            {long && <button className="quiet" onClick={() => setWhole(!whole)}>{whole ? 'Show less' : 'Show where it came from'}</button>}
        </div>
    );
}

const PICTURES = ['image/png', 'image/jpeg', 'image/gif', 'image/webp'];

/** The address of what is shown as a picture. */
export function pictureOf(output: Output): string | undefined {
    if (output.type !== 'data' || typeof output.data['text/html'] === 'string') return undefined;
    for (const type of PICTURES) {
        const picture = output.data[type];
        if (typeof picture === 'string') return `data:${type};base64,${picture.replace(/\s/g, '')}`;
    }
    const svg = output.data['image/svg+xml'];
    return typeof svg === 'string' ? `data:image/svg+xml;charset=utf-8,${encodeURIComponent(svg)}` : undefined;
}

/** What it says, without colours. */
export function textOf(output: Output): string {
    const plain = (text: string): string => colored(settle(text)).map((span) => span.text).join('');
    if (output.type === 'stream') return plain(output.text);
    if (output.type === 'error') return plain(tracebackText(output));
    const text = output.type === 'data' ? output.data['text/plain'] ?? output.data['text/markdown'] ?? output.data['text/latex'] : undefined;
    return typeof text === 'string' ? plain(text) : '';
}

const OutputView = memo(function OutputView({ output }: { output: Output }): React.JSX.Element {
    switch (output.type) {
        case 'stream': return (
            <>
                {output.cut && <p className="note">There was more before this: only the end is shown.</p>}
                <Terminal text={output.text} error={output.name === 'stderr'} />
            </>
        );
        case 'error': return <Failure output={output} />;
        case 'data': return <Data data={output.data} />;
        case 'other': return <p className="note">This page can't show this output ({String(output.raw.output_type)}).</p>;
    }
});

export const Outputs = memo(function Outputs({ outputs }: { outputs: readonly Output[] }): React.JSX.Element | null {
    if (outputs.length === 0) return null;
    return <div className="outputs">{outputs.map((output, i) => <OutputView key={i} output={output} />)}</div>;
});
