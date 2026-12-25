// The reference of all that @damurka/jovian exports, from lib/ itself: each declaration as it is written there, with
// its comments, less what is private.
import { join, relative } from 'node:path';
import ts from 'typescript';

const GROUPS = [
    ['sessions', 'Sessions, jobs and comms', /^session\/(session-manager|comm|job|r-session|stata-session|supervisor-client)\./],
    ['installations', 'Installations of R, Python and Stata', /^session\/runtimes\./],
    ['packages', 'Installing packages', /^session\/(r|python)-packages\./],
    ['options-and-results', 'Options and results', /^types\/engine\./],
    ['messages', 'Jupyter messages', /^types\//],
    ['middleware', 'Middleware', /^middleware\//]
];

/** One page for each group: { slug, title, names, source }. */
export function exportPages(root) {
    const lib = join(root, 'lib');
    const program = ts.createProgram([join(lib, 'index.ts')], {
        target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.NodeNext, moduleResolution: ts.ModuleResolutionKind.NodeNext,
        strict: true, noEmit: true, skipLibCheck: true, types: []
    });
    const checker = program.getTypeChecker();
    const pages = GROUPS.map(([slug, title, files]) => ({ slug, title, files, entries: [] }));
    for (const exported of checker.getExportsOfModule(checker.getSymbolAtLocation(program.getSourceFile(join(lib, 'index.ts'))))) {
        const symbol = exported.flags & ts.SymbolFlags.Alias ? checker.getAliasedSymbol(exported) : exported;
        const declaration = symbol.declarations?.[0];
        if (!declaration) throw new Error(`lib/index.ts exports ${exported.name}, which is declared nowhere`);
        const file = relative(lib, declaration.getSourceFile().fileName).replaceAll('\\', '/');
        const page = pages.find((one) => one.files.test(file));
        if (!page) throw new Error(`${exported.name} (lib/${file}) has no page: add its file to GROUPS in site/exports.mjs`);
        page.entries.push({ name: exported.name, own: symbol.name, file, text: textOf(declaration), code: codeOf(declaration, checker) });
    }
    return pages.map(({ slug, title, entries }) => ({
        slug, title,
        names: `${entries.slice(0, 4).map(({ name }) => name).join(', ')}${entries.length > 4 ? ` and ${entries.length - 4} more` : ''}.`,
        source: [
            `# ${title}`,
            'Every name of this kind that `@damurka/jovian` exports, as it is declared. This page is made from the source.',
            ...entries.sort((a, b) => a.name.localeCompare(b.name)).map(({ name, own, file, text, code }) => [
                `## \`${name}\``, text, own !== name && `Declared as \`${own}\`.`,
                `\`\`\`typescript\n${code}\n\`\`\``, `Source: [\`lib/${file}\`](lib/${file})`
            ].filter(Boolean).join('\n\n'))
        ].join('\n\n') + '\n'
    }));
}

const isHidden = (member) => (ts.getCombinedModifierFlags(member) & (ts.ModifierFlags.Private | ts.ModifierFlags.Protected)) !== 0
    || (member.name && ts.isPrivateIdentifier(member.name))
    || ts.getJSDocTags(member).some((tag) => tag.tagName.text === 'internal');

/** The comments above a declaration, as they are written. */
function comments(node) {
    const { text } = node.getSourceFile();
    return (ts.getLeadingCommentRanges(text, node.pos) ?? []).map(({ pos, end }) => text.slice(pos, end)).filter((one) => one.startsWith('/**'));
}

/** Without the indentation it has where it is written. */
function outdent(text) {
    const [first, ...rest] = text.replaceAll('\r', '').split('\n');
    const by = Math.min(...rest.filter((line) => line.trim()).map((line) => /^ */.exec(line)[0].length));
    return [first, ...rest.map((line) => line.slice(Number.isFinite(by) ? by : 0))].join('\n');
}
/** (the lines of a comment are one space further in than its first) */
const comment = (text) => outdent(text).replace(/\n(?=\*)/g, '\n ');

function textOf(node) {
    // (only the last: one before it may be the file's)
    const above = comments(ts.isVariableDeclaration(node) ? node.parent.parent : node).at(-1) ?? '';
    return above.replaceAll('\r', '').replace(/^\/\*\*|\*\/$/g, '').replace(/^[ \t]*\* ?/gm, '').trim()
        .replace(/\{@link ([^}]+)\}/g, '`$1`').replace(/^@(\w+)/gm, '\n**$1:**');
}

function codeOf(node, checker) {
    if (ts.isVariableDeclaration(node)) return `const ${node.name.getText()}: ${typeOf(node, checker)}`;
    if (ts.isFunctionDeclaration(node)) return signature(node, checker, 'function ');
    if (!ts.isClassDeclaration(node)) return outdent(node.getText()).replace(/^export /, '');
    const heritage = (node.heritageClauses ?? []).map((one) => ` ${one.getText()}`).join('');
    const members = node.members.filter((member) => !isHidden(member) && !ts.isClassStaticBlockDeclaration(member)).map((member) => {
        const above = comments(member).map((one) => `${comment(one)}\n`).join('');
        const modifiers = ['static', 'readonly'].filter((word) => member.modifiers?.some((one) => one.getText() === word)).map((word) => `${word} `).join('');
        if (ts.isPropertyDeclaration(member)) return `${above}${modifiers}${member.name.getText()}${member.questionToken ? '?' : ''}: ${typeOf(member, checker)};`;
        return `${above}${signature(member, checker, modifiers)};`;
    });
    return `class ${node.name.text}${heritage} {\n${members.join('\n\n').replace(/^(?=.)/gm, '    ')}\n}`;
}

const typeOf = (node, checker) => node.type ? outdent(node.type.getText())
    : checker.typeToString(checker.getTypeAtLocation(node), node, ts.TypeFormatFlags.NoTruncation);

function signature(node, checker, before) {
    // (that a parameter is kept as `private` is the constructor's own business)
    const parameters = node.parameters.map((one) => outdent(one.getText()).replace(/^((private|protected|public|readonly) )+/, '')).join(', ');
    if (ts.isConstructorDeclaration(node)) return `constructor(${parameters})`;
    const generic = node.typeParameters ? `<${node.typeParameters.map((one) => one.getText()).join(', ')}>` : '';
    const accessor = ts.isGetAccessor(node) ? 'get ' : ts.isSetAccessor(node) ? 'set ' : '';
    const returns = node.type?.getText()
        ?? checker.typeToString(checker.getReturnTypeOfSignature(checker.getSignatureFromDeclaration(node)), node, ts.TypeFormatFlags.NoTruncation);
    return `${before}${accessor}${node.name.getText()}${node.questionToken ? '?' : ''}${generic}(${parameters})${accessor === 'set ' ? '' : `: ${returns}`}`;
}
