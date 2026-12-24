// Docly, loaded in spite of a fault in what npm has of it (0.2.0 to 0.3.0): its files import `@docly/core` and
// `./assets.js`, which are in the package, but as dist/core.js and dist/assets.js. Once a release is mended, import
// '@damurka/docly' instead and delete this file.
import { registerHooks } from 'node:module';

const dist = new URL('./node_modules/@damurka/docly/dist/', import.meta.url);
registerHooks({
    resolve(specifier, context, next) {
        if (specifier === '@docly/core') return { url: new URL('core.js', dist).href, shortCircuit: true };
        if (specifier === './assets.js' && context.parentURL?.includes('/@damurka/docly/src/')) return { url: new URL('assets.js', dist).href, shortCircuit: true };
        return next(specifier, context);
    }
});

export const { createHandler, DoclyCore } = await import('@damurka/docly');
