// A box above a page of problems (<details>): paste an error, and what it is about is shown and opened.
(() => {
    const problems = [...document.querySelectorAll('.guide-body details')];
    if (problems.length < 5) return;
    const body = document.querySelector('.guide-body');
    const words = (text) => new Set(text.toLowerCase().match(/[\p{L}\p{N}_]{2,}/gu) ?? []);
    const small = new Set(['the', 'to', 'is', 'it', 'or', 'of', 'in', 'my', 'an', 'as', 'was', 'not', 'for', 'and', 'on', 'be', 'error', 'jovian']);
    const known = problems.map((one) => ({ one, title: words(one.querySelector('summary').textContent), all: words(one.textContent) }));

    const box = document.createElement('div');
    box.className = 'find';
    box.innerHTML = '<label for="find">What does it say?</label><input id="find" type="search" autocomplete="off" spellcheck="false" placeholder="Paste the error you got"><p role="status"></p>';
    body.querySelector('h2').before(box);
    const [input, status] = [box.querySelector('input'), box.querySelector('p')];

    /** How much of the words asked for a problem has; those of its title count most. */
    const score = (asked, { title, all }) => {
        let points = 0;
        for (const word of asked) {
            const in_ = (set) => set.has(word) || (word.length > 3 && [...set].some((other) => other.startsWith(word)));
            points += in_(title) ? 3 : in_(all) ? 1 : 0;
        }
        return points / (asked.length * 3);
    };
    input.addEventListener('input', () => {
        const every = [...words(input.value)];
        const telling = every.filter((word) => !small.has(word));
        const asked = telling.length ? telling : every;
        const found = asked.length ? known.map((one) => ({ ...one, points: score(asked, one) })).sort((a, b) => b.points - a.points) : [];
        const best = found[0]?.points ?? 0;
        // A pasted error has more in it than the problem's title: what counts is to be near the best
        const shown = new Set(found.filter(({ points }) => points > 0 && points >= best * 0.6).slice(0, 8).map(({ one }) => one));
        for (const one of problems) {
            one.hidden = asked.length > 0 && !shown.has(one);
            one.open = shown.size > 0 && one === found[0].one;
        }
        // A heading with nothing below it, and what is not about a problem
        body.classList.toggle('finding', asked.length > 0);
        for (const heading of body.querySelectorAll('h2')) {
            let next = heading.nextElementSibling;
            let any = false;
            for (; next && next.tagName !== 'H2'; next = next.nextElementSibling) any ||= next.tagName === 'DETAILS' && !next.hidden;
            heading.hidden = asked.length > 0 && !any;
        }
        status.textContent = !asked.length ? '' : shown.size ? `${shown.size} of ${problems.length} problems` : 'Nothing here says that. Try fewer words, or open an issue.';
    });
})();
