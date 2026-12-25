// The WebSocket to a kernel. A lost connection is made again, for as long as the page is open.
import { BASE } from './server.ts';

export interface KernelMessage {
    channel?: string;
    header: { msg_id: string; msg_type: string };
    parent_header: { msg_id?: string };
    content: Record<string, unknown>;
}

export type ConnectionState = 'connecting' | 'open' | 'lost';

export const newId = (): string => Array.from(crypto.getRandomValues(new Uint8Array(16)), (byte) => byte.toString(16).padStart(2, '0')).join('');

/** A message as it came: text, or, when buffers go with it, the text as the first of several pieces. */
export function decodeMessage(data: string | ArrayBuffer): KernelMessage {
    if (typeof data === 'string') return JSON.parse(data) as KernelMessage;
    const view = new DataView(data);
    const start = view.getUint32(4);
    const end = view.getUint32(0) > 1 ? view.getUint32(8) : data.byteLength;
    return JSON.parse(new TextDecoder().decode(new Uint8Array(data, start, end - start))) as KernelMessage;
}

export class KernelConnection {
    private readonly kernelId: string;
    private readonly onMessage: (message: KernelMessage) => void;
    private readonly onState: (state: ConnectionState) => void;
    private readonly session = newId();
    private socket: WebSocket | undefined;
    private waiting: string[] = [];
    private timer: ReturnType<typeof setTimeout> | undefined;
    private tries = 0;
    private closed = false;

    constructor(kernelId: string, onMessage: (message: KernelMessage) => void, onState: (state: ConnectionState) => void) {
        this.kernelId = kernelId;
        this.onMessage = onMessage;
        this.onState = onState;
        onState('connecting');
        this.connect();
    }

    private connect(): void {
        const url = new URL(`api/kernels/${this.kernelId}/channels?session_id=${this.session}`, BASE);
        url.protocol = url.protocol === 'https:' ? 'wss:' : 'ws:';
        const socket = this.socket = new WebSocket(url);
        socket.binaryType = 'arraybuffer';
        socket.onopen = () => {
            this.tries = 0;
            for (const text of this.waiting.splice(0)) socket.send(text);
            this.onState('open');
        };
        socket.onmessage = ({ data }) => {
            if (!this.closed) this.onMessage(decodeMessage(data as string | ArrayBuffer));
        };
        socket.onclose = () => {
            if (this.closed) return;
            this.onState('lost');
            this.timer = setTimeout(() => this.connect(), Math.min(500 * 2 ** this.tries++, 15_000));
        };
    }

    /**
     * Sends a request, now or once there is a connection. Returns its id, which the answers name as their parent.
     * `answered`: this is itself the answer to that message, which the kernel asked.
     */
    send(type: string, content: Record<string, unknown>, answered?: KernelMessage['header']): string {
        const id = newId();
        const header = { msg_id: id, msg_type: type, session: this.session, username: '', date: new Date().toISOString(), version: '5.3' };
        const text = JSON.stringify({ channel: answered ? 'stdin' : 'shell', header, parent_header: answered ?? {}, metadata: {}, content, buffers: [] });
        if (this.socket?.readyState === WebSocket.OPEN) this.socket.send(text);
        else this.waiting.push(text);
        return id;
    }

    close(): void {
        this.closed = true;
        clearTimeout(this.timer);
        this.socket?.close();
    }
}
