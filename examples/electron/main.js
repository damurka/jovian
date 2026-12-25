// The main process: it owns the session, and does what the window asks.
import { app, BrowserWindow, ipcMain } from 'electron';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { SessionManager } from '../../dist/lib/index.js';

// In a packaged app, Jovian's programs are beside app.asar: nothing can be started from inside it
if (app.isPackaged) {
    process.env.JOVIAN_NATIVE_DIR = join(process.resourcesPath, 'app.asar.unpacked/node_modules/@damurka', `jovian-${process.platform}-${process.arch}`, 'bin');
}

const manager = new SessionManager();
const fileOf = (name) => fileURLToPath(new URL(name, import.meta.url));
let window;
let session;                     // a promise: whoever asks first starts R, the others wait for the same one

function tell(channel, message) {
    if (window && !window.isDestroyed()) window.webContents.send(channel, message);
}

async function start() {
    const started = await manager.createSession({ kernelType: 'r', workingDirectory: app.getPath('home') });
    started.on('error', () => {});                              // the window shows it, from the message
    started.on('message', ({ msgType, content }) => tell('output', { msgType, content }));
    started.on('exit', ({ reason }) => {
        session = undefined;                                    // the next run starts a new one
        tell('ended', reason);
    });
    return started;
}

ipcMain.handle('run', async (_event, code) => {
    try {
        session ??= start();
        await (await session).execute(String(code), { timeout: 0 });
    } catch (error) {
        return error.message;                                   // R didn't start, or ended while it ran
    }
});
ipcMain.handle('stop', async () => (await session)?.interrupt());

function openWindow() {
    window = new BrowserWindow({ width: 900, height: 700, webPreferences: { preload: fileOf('preload.cjs') } });
    window.loadFile(fileOf('index.html'));
}

app.whenReady().then(openWindow);
app.on('activate', () => { if (BrowserWindow.getAllWindows().length === 0) openWindow(); });
app.on('window-all-closed', () => { if (process.platform !== 'darwin') app.quit(); });

// Before the app goes, stop R. It gets five seconds
let stopped = false;
app.on('before-quit', async (event) => {
    if (stopped) return;
    event.preventDefault();
    await Promise.race([manager.stopAll(), new Promise((resolve) => { setTimeout(resolve, 5000); })]);
    manager.killAll();
    stopped = true;
    app.quit();
});
