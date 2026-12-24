// The button that opens the sidebar in a narrow window. Docly 0.3.0 opens it and, by the same click, closes it as one
// beside the sidebar: so the click is dealt with here, before Docly has it. Its closing by a click elsewhere is right.
(() => {
    const button = document.querySelector('.menu-btn');
    const sidebar = document.querySelector('.sidebar');
    if (!button || !sidebar) return;
    const isOpen = () => document.body.classList.contains('nav-open');
    sidebar.id ||= 'sidebar';
    button.setAttribute('aria-controls', sidebar.id);
    const say = () => button.setAttribute('aria-expanded', String(isOpen()));
    say();
    new MutationObserver(say).observe(document.body, { attributes: true, attributeFilter: ['class'] });
    window.addEventListener('click', (event) => {
        if (!event.target.closest?.('.menu-btn')) return;
        event.stopImmediatePropagation();
        document.body.classList.toggle('nav-open');
    }, true);
    window.addEventListener('keydown', (event) => {
        if (event.key !== 'Escape' || !isOpen()) return;
        document.body.classList.remove('nav-open');
        button.focus();
    });
})();
