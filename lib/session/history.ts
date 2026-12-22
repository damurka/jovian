import type { ExecutionHistoryEntry } from '../types/index.js';
import type { JupyterMessage } from '../types/messages.js';
import { MessageParser, type RawEnvelope } from '../messaging/message-parser.js';

const MAX_ENTRIES = 200;
// Of printed text in each entry: the newest is kept.
const MAX_STREAM_CHARS = 500_000;

/** One execution, as the supervisor's own history has it (an `ask` for "history"). */
export interface RecordedExecution {
    /** The execute_request's msg_id. */
    id: string;
    code: string;
    executionCount?: number;
    time: number;
    truncated?: boolean;
    messages: RawEnvelope[];
}

/**
 * This client's copy of what its session ran, which Session.getHistory() gives at once. Themisto keeps the history
 * itself, whoever is connected: a client that attaches starts from that, and adds what it is sent from then on.
 */
export class HistoryCopy {
    readonly entries: ExecutionHistoryEntry[] = [];
    private readonly byMsgId = new Map<string, ExecutionHistoryEntry>();
    private readonly streamChars = new WeakMap<ExecutionHistoryEntry, number>();

    constructor(recorded: RecordedExecution[] = []) {
        for (const { id, messages, ...about } of recorded) {
            const entry: ExecutionHistoryEntry = { ...about, messages: messages.map((message) => ({ ...MessageParser.from(message, JSON.stringify(message)), timestamp: about.time })) };
            this.entries.push(entry);
            this.streamChars.set(entry, entry.messages.reduce((sum, message) => sum + streamLength(message), 0));
            this.byMsgId.set(id, entry);
        }
    }

    add(message: JupyterMessage): void {
        if (message.msgType === 'execute_input') {
            const { code, execution_count: executionCount } = message.content as { code?: string; execution_count?: number };
            const entry: ExecutionHistoryEntry = { code: code ?? '', executionCount, time: Date.now(), messages: [] };
            this.entries.push(entry);
            this.byMsgId.set(message.parentMsgId, entry);
            if (this.entries.length > MAX_ENTRIES) {
                const removed = this.entries.shift();
                for (const [id, one] of this.byMsgId) if (one === removed) this.byMsgId.delete(id);
            }
            return;
        }
        // (a question long answered by the time anyone reads this)
        if (message.msgType === 'input_request') return;
        const entry = this.byMsgId.get(message.parentMsgId);
        if (!entry) return;
        entry.messages.push(message);
        let total = (this.streamChars.get(entry) ?? 0) + streamLength(message);
        while (total > MAX_STREAM_CHARS) {
            const index = entry.messages.findIndex((m) => m.msgType === 'stream');
            if (index < 0 || index === entry.messages.length - 1) break; // at least the last
            total -= streamLength(entry.messages[index]);
            entry.messages.splice(index, 1);
            entry.truncated = true;
        }
        this.streamChars.set(entry, total);
    }
}

function streamLength(message: JupyterMessage): number {
    const text = message.msgType === 'stream' ? (message.content as { text?: unknown } | undefined)?.text : undefined;
    return typeof text === 'string' ? text.length : 0;
}
