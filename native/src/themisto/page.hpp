#pragma once

#include <string>

namespace themisto
{
    // The pages of Themisto's own that a person sees: the login, and what went wrong. Each is one file, picture and all:
    // its Content-Security-Policy allows nothing from elsewhere, and no script.
    //
    // Colours and picture are those of the site (site/assets/theme.css, jupiter.svg) and the notebook page.
    inline constexpr const char* kPageHead = R"html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Jovian</title>
<style>
:root {
    color-scheme: light dark;
    --text: light-dark(#241d2d, #eee8f0); --dim: light-dark(#5c5365, #b5abbc); --line: light-dark(#d9cfc8, #453b52);
    --back: light-dark(#fff, #131019); --field: light-dark(#faf7f5, #1a1622);
    --accent: light-dark(#ad3f19, #f4a56c); --on-accent: light-dark(#fff, #20130a); --red: light-dark(#c0272d, #ff7a78);
}
* { box-sizing: border-box; }
body { margin: 0; min-height: 100vh; display: grid; grid-template-columns: minmax(0, 1.15fr) minmax(0, 1fr); font: 17px/1.5 system-ui, "Segoe UI", sans-serif; color: var(--text); background: var(--back); }
body::before { content: ""; position: fixed; inset: 0 0 auto; height: 4px; z-index: 1; background: linear-gradient(90deg, #9a6a55 0 9%, #ecd2b0 0 17%, #b5552f 0 34%, #f3e2c8 0 47%, #a84a28 0 66%, #e7c49b 0 78%, #c98a5e 0 90%, #85594c 0); }
.sky { display: grid; place-items: center; padding: 32px; overflow: hidden; background:
    radial-gradient(circle at 12% 18%, #fff9 0 1px, #0000 1.6px), radial-gradient(circle at 83% 11%, #fffa 0 1.2px, #0000 1.9px),
    radial-gradient(circle at 27% 84%, #fff7 0 1px, #0000 1.6px), radial-gradient(circle at 68% 91%, #fff8 0 1.2px, #0000 1.9px),
    radial-gradient(circle at 93% 63%, #fff6 0 1px, #0000 1.6px), radial-gradient(circle at 6% 55%, #fff8 0 1.2px, #0000 1.9px),
    radial-gradient(circle at 46% 7%, #fff6 0 1px, #0000 1.6px), #171120; }
.sky svg { width: 100%; max-width: 640px; height: auto; max-height: 86vh; }
main { align-self: center; width: 100%; max-width: 25rem; margin: 0 auto; padding: 48px 32px; }
h1 { margin: 0 0 6px; font-size: 38px; line-height: 1.1; letter-spacing: -.03em; }
p { margin: 0 0 24px; color: var(--dim); }
a { color: var(--accent); text-underline-offset: 3px; }
li { margin: 8px 0; }
label { font-weight: 600; }
input, button { display: block; width: 100%; font: inherit; padding: 12px 15px; border-radius: 11px; border: 1px solid var(--line); color: inherit; background: var(--field); }
input { margin: 7px 0 14px; }
button { border-color: var(--accent); background: var(--accent); color: var(--on-accent); font-weight: 650; cursor: pointer; }
button:hover { background: color-mix(in srgb, var(--accent) 88%, var(--text)); }
:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.error { padding: 11px 15px; border-radius: 11px; color: var(--red); background: color-mix(in srgb, var(--red) 11%, transparent); }
details { margin-top: 24px; color: var(--dim); font-size: 15.5px; }
summary { width: fit-content; cursor: pointer; }
details p { margin: 8px 0 0; }
code { font: .9em ui-monospace, Consolas, monospace; }
@media (max-width: 820px) {
    body { grid-template-columns: minmax(0, 1fr); grid-template-rows: auto 1fr; }
    .sky { padding: 14px 16px 4px; }
    .sky svg { max-height: 34vh; }
    main { align-self: start; padding: 28px 24px 40px; }
}
</style>
</head>
<body>
<div class="sky">
)html";

    inline constexpr const char* kPagePicture = R"html(<svg viewBox="0 0 640 560" role="img" aria-label="Jupiter and its moons Themisto, Elara, Carpo and Callisto">
<defs>
<clipPath id="disc"><circle cx="320" cy="280" r="178"/></clipPath>
<filter id="stir" x="-10%" y="-10%" width="120%" height="120%"><feTurbulence type="fractalNoise" baseFrequency=".006 .045" numOctaves="4" seed="11"/><feDisplacementMap in="SourceGraphic" scale="34" xChannelSelector="R" yChannelSelector="G"/></filter>
<radialGradient id="shade" cx=".34" cy=".32" r=".78"><stop offset="0" stop-color="#fff3df" stop-opacity=".28"/><stop offset=".45" stop-color="#2a1220" stop-opacity="0"/><stop offset=".8" stop-color="#1a0b18" stop-opacity=".55"/><stop offset="1" stop-color="#0c0611" stop-opacity=".9"/></radialGradient>
<radialGradient id="glow"><stop offset=".62" stop-color="#e08a4e" stop-opacity=".3"/><stop offset="1" stop-color="#e08a4e" stop-opacity="0"/></radialGradient>
</defs>
<circle cx="320" cy="280" r="272" fill="url(#glow)"/>
<g fill="none" stroke="#f4dcc4" stroke-opacity=".3" stroke-width="1.2" transform="rotate(-16 320 280)"><path d="M80 280a240 62 0 0 1 480 0"/><path d="M32 280a288 92 0 0 1 576 0"/></g>
<g clip-path="url(#disc)">
<g transform="rotate(-8 320 280)" filter="url(#stir)"><path fill="#d9b48f" d="M100 60h440v440H100z"/><path fill="#9a6a55" d="M100 80h440v42H100z"/><path fill="#ecd2b0" d="M100 140h440v34H100z"/><path fill="#b5552f" d="M100 188h440v44H100z"/><path fill="#8a3a22" d="M100 210h440v10H100z"/><path fill="#f3e2c8" d="M100 240h440v46H100z"/><path fill="#dba872" d="M100 262h440v7H100z"/><path fill="#a84a28" d="M100 298h440v48H100z"/><path fill="#7b3220" d="M100 318h440v9H100z"/><path fill="#e7c49b" d="M100 356h440v28H100z"/><path fill="#b27b5c" d="M100 394h440v20H100z"/><path fill="#85594c" d="M100 424h440v70H100z"/></g>
<g transform="rotate(-8 320 280)"><ellipse cx="392" cy="350" rx="42" ry="23" fill="#f0d3ae" opacity=".75"/><ellipse cx="392" cy="350" rx="33" ry="17" fill="#c04a26"/><ellipse cx="389" cy="348" rx="19" ry="8" fill="#dd7a4c"/></g>
<circle cx="320" cy="280" r="179" fill="url(#shade)"/>
</g>
<g fill="none" stroke="#f4dcc4" stroke-opacity=".62" stroke-width="1.2" transform="rotate(-16 320 280)"><path d="M80 280a240 62 0 0 0 480 0"/><path d="M32 280a288 92 0 0 0 576 0"/></g>
<circle cx="99" cy="362" r="13" fill="#8fc0f2"/><circle cx="258" cy="391" r="10" fill="#ffd166"/><circle cx="258" cy="391" r="15" fill="none" stroke="#ffd166" stroke-width="1.2" stroke-opacity=".45"/><circle cx="552" cy="236" r="12" fill="#86dcc0"/><circle cx="430" cy="66" r="9" fill="#f3e2c8"/>
</svg>
)html";

    /** `body` is HTML of our own. */
    inline std::string pageOf(const std::string& body)
    {
        return std::string(kPageHead) + kPagePicture + "</div>\n<main>\n" + body + "\n</main>\n</body>\n</html>\n";
    }
}
