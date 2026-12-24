// Where each page of the documentation is on the site. A folder is a tab, a folder in it a group in the sidebar; both
// in this order. TABS names the tabs, the folder its group. A page of site/pages/ that is missing here fails the build.
//
// [page on the site, file in the repository, what a card says of it, name if not its title]
export const PAGES = [
    ['index', 'site/home.md'],

    ['get-started/install', 'site/pages/install.md', 'What you need on each platform, and the settings you can leave alone.'],
    ['get-started/first-session', 'site/pages/getting-started.md', 'From an empty folder to R and Python answering you, in a few minutes.', 'Your first session'],
    ['get-started/environments', 'site/pages/guides/environments.md', 'Choose which installation a session uses.', 'R, Python and Stata'],
    ['get-started/packages', 'site/pages/guides/packages.md', 'Make sure the R and Python packages your app needs are there.'],
    ['get-started/notebook', 'site/pages/guides/notebook.md', 'Write and run notebooks in your browser. No code needed.'],
    ['get-started/examples', 'examples/README.md', 'Whole programs to run and change.'],
    ['get-started/troubleshooting', 'site/pages/troubleshooting.md', 'Error messages, what causes them and what to do.'],

    ['guides/sessions/lifecycle', 'site/pages/guides/sessions-lifecycle.md', 'Create, stop, restart and share sessions, and what happens when one crashes.'],
    ['guides/sessions/interactive-input', 'site/pages/guides/interactive-input.md', 'Answer readline() and input() from your own interface.'],
    ['guides/sessions/interrupting', 'site/pages/guides/interrupting.md', 'Stop running code and keep the session.', 'Interrupting'],
    ['guides/sessions/history', 'site/pages/guides/history.md', 'What a session ran, during its life and after it.'],
    ['guides/sessions/comms', 'site/pages/guides/comms.md', 'Two-way messages between your app and code in the kernel.'],
    ['guides/sessions/debugging', 'site/pages/guides/debugging.md', 'Breakpoints, stepping and variables in R.', 'Debugging R'],
    ['guides/servers-and-hosting/server', 'site/pages/guides/server.md', 'Let browsers, other machines, Jupyter clients or JupyterHub in.'],
    ['guides/servers-and-hosting/hosting', 'site/pages/guides/hosting.md', 'Serve a folder of Shiny apps to visitors.'],
    ['guides/servers-and-hosting/jupyter', 'site/pages/guides/jupyter.md', 'Jovian\'s kernels in JupyterLab, and Jupyter\'s kernels in Jovian.'],
    ['guides/other-languages/wrapper', 'site/pages/guides/writing-a-wrapper.md', 'What a client has to do, with a small one in Python.', 'Writing a wrapper'],
    ['guides/other-languages/cpp', 'site/pages/cpp-usage.md', 'Use the libraries that the kernels are built on.', 'From C++'],

    ['reference/library/session-manager', 'site/pages/api/README.md', 'Start sessions, find them again and end them; events and errors.', 'SessionManager'],
    ['reference/library/session', 'site/pages/api/session.md', 'Every method, property and event of a session.', 'Session and Comm'],
    ['reference/library/types', 'site/pages/api/types.md', 'The options you give and the results you get.'],
    // here come reference/every-export/*, made from lib/ (exports.mjs)
    ['reference/themisto-and-kernels/protocol', 'site/pages/protocol.md', 'The HTTP addresses, WebSocket frames and Jupyter messages.', 'Protocol and HTTP API'],
    ['reference/themisto-and-kernels/kernels', 'site/pages/kernels.md', 'How Elara, Carpo and Callisto work, and where they differ.', 'The kernels'],

    ['contributing/contribute', 'CONTRIBUTING.md', 'Your first change, step by step, and what we look for.', 'How to contribute'],
    ['contributing/architecture', 'site/pages/architecture/overview.md', 'The parts, their processes and threads, and how a message travels.', 'Architecture'],
    ['contributing/building', 'site/pages/building.md', 'Compile the kernels and the library yourself.'],
    ['contributing/development', 'site/pages/development.md', 'How the repository is laid out, and how to test a change.'],
    ['contributing/playground', 'site/pages/guides/playground.md', 'A page to try the kernels on while you change them.', 'The playground'],
    ['contributing/hera', 'packages/hera/README.md', 'The R code inside the R kernel, and how to change it.', 'hera, the R code'],
    ['contributing/releasing', 'site/pages/releasing.md', 'From a tag to the packages on npm.'],
    ['contributing/licences', 'THIRD_PARTY_NOTICES.md', 'The work of others that Jovian builds on, and its licences.', 'Licences']
];

/** The first page of each tab: its name, and what it says above the cards of its pages. */
export const TABS = {
    'get-started': ['Get started', 'Install Jovian, run a first session, then choose which R, Python or Stata it uses.'],
    guides: ['Guides', 'Each guide takes one job from start to finish.'],
    reference: ['Reference', 'Every class, option, message and address, for when you know what you are looking for.'],
    contributing: ['Contributing', 'How Jovian works inside, and how to build, test and release it.']
};
