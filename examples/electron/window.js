// The window: it sends code, and shows what comes back.
const $ = (id) => document.getElementById(id);

function add(element) {
    $('output').append(element);
    element.scrollIntoView();
}

function addText(text, name = '') {
    const element = document.createElement('pre');
    element.className = name;
    element.append(text);
    add(element);
}

window.r.onOutput(({ msgType, content }) => {
    if (msgType === 'stream') return addText(content.text, content.name);
    if (msgType === 'error') return addText(content.evalue, 'error');
    if (msgType !== 'execute_result' && msgType !== 'display_data') return;
    const png = content.data['image/png'];
    if (!png) return addText(content.data['text/plain']);
    const image = new Image(content.metadata['image/png'].width);
    image.src = `data:image/png;base64,${png}`;
    add(image);
});
window.r.onEnded((reason) => addText(`R has ended: ${reason}. Run something to start it again.`, 'error'));

$('run').addEventListener('click', async () => {
    $('run').disabled = true;
    $('stop').disabled = false;
    const problem = await window.r.run($('code').value);
    if (problem) addText(problem, 'error');
    $('run').disabled = false;
    $('stop').disabled = true;
});
$('stop').addEventListener('click', () => window.r.stop());
