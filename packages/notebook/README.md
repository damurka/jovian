# @damurka/jovian-notebook

A notebook page for the browser. Themisto serves it (`themisto --notebook`, [guide](https://jovian.damurka.com/get-started/notebook)); it speaks only the Jupyter Server's own API, so it works on one of those as well. It is published in the platform packages (`bin/notebook`), not on its own.

```bash
npm ci
npm run build    # types, then dist/notebook at the root of the repository
npm test         # needs no browser; checks the size of what was built, too
npm run test:browser    # the built page in your Chrome or Edge, on Themisto (and on a Jupyter Server: see the test)
```

| File | |
|---|---|
| `src/server.ts` | The server's REST API |
| `src/connection.ts` | The WebSocket to a kernel; a lost one is made again |
| `src/kernel.ts` | The notebook's kernel, from start to end |
| `src/notebook.ts` | Cells and outputs, and what the kernel's messages do to them |
| `src/completion.ts` | What a kernel answers to "how may this go on?" |
| `src/theme.ts` | Light or dark |
| `src/terminal.ts`, `src/markdown.ts` | Text with ANSI codes; Markdown and maths |
| `src/app.tsx`, `src/editor.tsx`, `src/outputs.tsx` | The interface; only `editor.tsx` knows CodeMirror |
| `public/frame.html` | Where an output's HTML runs: a sandboxed frame |

Notebooks may be someone else's. Nothing in one may become HTML of the page itself: HTML outputs go to the frame, HTML in Markdown is shown as text, SVG is shown as a picture.
