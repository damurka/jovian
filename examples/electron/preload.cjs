// All that the window may ask of the main process.
const { contextBridge, ipcRenderer } = require('electron');

contextBridge.exposeInMainWorld('r', {
    run: (code) => ipcRenderer.invoke('run', code),
    stop: () => ipcRenderer.invoke('stop'),
    onOutput: (listener) => ipcRenderer.on('output', (_event, message) => listener(message)),
    onEnded: (listener) => ipcRenderer.on('ended', (_event, reason) => listener(reason))
});
