import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { defineConfig, type Plugin } from 'vite';

/** licenses.txt: the licences of all that the page is made of, which go where it goes. */
function licenses(): Plugin {
    return {
        name: 'licenses',
        generateBundle(_, bundle) {
            const packages = new Map<string, string>();
            for (const file of Object.values(bundle)) {
                for (const id of file.type === 'chunk' ? file.moduleIds : file.originalFileNames.map((name) => resolve(import.meta.dirname, name))) {
                    const folder = /^\0?(.*[\\/]node_modules[\\/](?:@[^\\/]+[\\/])?[^\\/]+)[\\/]/.exec(id)?.[1];
                    if (!folder || !existsSync(join(folder, 'package.json')) || packages.has(folder)) continue;
                    const { name, version, license } = JSON.parse(readFileSync(join(folder, 'package.json'), 'utf8')) as Record<string, string>;
                    const text = readdirSync(folder).find((one) => /^licen[cs]e/i.test(one));
                    if (!text) this.error(`${name} has no licence text`);
                    packages.set(folder, `${name} ${version} (${license})\n\n${readFileSync(join(folder, text), 'utf8').trim()}\n`);
                }
            }
            this.emitFile({ type: 'asset', fileName: 'licenses.txt', source: [...packages.values()].sort().join(`\n${'-'.repeat(80)}\n\n`) });
        }
    };
}

// Relative addresses: the page is served under any path (a JupyterHub user's, a proxy's).
export default defineConfig({
    base: './',
    plugins: [{
        // KaTeX has each font three times, for browsers of ten years ago too: one is enough
        name: 'only-woff2',
        enforce: 'pre',
        transform: (code, id) => id.includes('katex') && id.includes('.css')
            ? code.replace(/,\s*url\([^)]*\.(?:woff|ttf)\)\s*format\((["'])[a-z]+\1\)/g, '') : undefined
    }, licenses()],
    build: {
        outDir: '../../dist/notebook',
        emptyOutDir: true,
        // A file of its own for everything: the page may not use data: for fonts and scripts (its Content-Security-Policy)
        assetsInlineLimit: 0,
        modulePreload: { polyfill: false }
    }
});
