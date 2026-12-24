// The supervisor's HTTP API. With node:http, not fetch(): that gives up on an answer after five minutes, and its parser is WebAssembly, which Node (24, on Windows) may still be optimising when a process ends right after stopAll(): it then aborts.
import { request as httpRequest, type IncomingMessage } from 'node:http';

/** Where the supervisor listens, and its access token. */
export interface SupervisorAddress {
    httpBase: string;
    token: string;
}

function send(address: SupervisorAddress, method: string, path: string, body?: unknown, timeout?: number): Promise<IncomingMessage> {
    return new Promise((resolve, reject) => {
        const text = body === undefined ? undefined : JSON.stringify(body);
        const request = httpRequest(address.httpBase + path, {
            method,
            agent: false,
            headers: {
                ...(address.token ? { authorization: `Bearer ${address.token}` } : {}),
                ...(text === undefined ? {} : { 'content-type': 'application/json', 'content-length': Buffer.byteLength(text) })
            }
        }, resolve);
        request.once('error', reject);
        if (timeout) request.setTimeout(timeout, () => request.destroy(new Error(`No answer within ${timeout} ms`)));
        request.end(text);
    });
}

async function textOf(response: IncomingMessage): Promise<string> {
    let text = '';
    response.setEncoding('utf8');
    for await (const chunk of response) text += chunk;
    return text;
}

function parsed(text: string): any {
    try {
        return JSON.parse(text);
    } catch {
        return undefined;
    }
}

/** A request and its JSON answer, whatever its status; `body` is undefined when there is none. */
export async function supervisorRequest(address: SupervisorAddress, method: string, path: string, body?: unknown, timeout?: number): Promise<{ status: number; body: any }> {
    const response = await send(address, method, path, body, timeout);
    return { status: response.statusCode ?? 0, body: parsed(await textOf(response)) };
}

function problemOf(status: number, body: any): string {
    if (typeof body?.error === 'string') return body.error;
    return status === 404
        ? 'The running supervisor is older than this version of Jovian and can\'t do this: stop its sessions, and a new one is started'
        : `The supervisor answered with HTTP ${status}`;
}

/** The JSON answer of a request; rejects with the supervisor's reason when it refuses. */
export async function supervisorAnswer<T>(address: SupervisorAddress, method: string, path: string, body?: unknown): Promise<T> {
    const answer = await supervisorRequest(address, method, path, body);
    if (answer.status < 200 || answer.status > 299) throw new Error(problemOf(answer.status, answer.body));
    return answer.body as T;
}

/** What is told of an install while it runs. */
export interface InstallListener<Progress> {
    onOutput?: ((line: string) => void) | undefined;
    onProgress?: ((progress: Progress) => void) | undefined;
}

/**
 * Follows an install to its result: a JSON object on each line, `{"type": "output" | "progress" | "result" | "error"}`
 * (native/src/themisto/http_api.cpp's mountInstalls()). Rejects with the error it ends with, under its `name`.
 */
export async function followInstall<Result, Progress = never>(stream: AsyncIterable<Buffer | string>, listener: InstallListener<Progress>): Promise<Result> {
    const decoder = new TextDecoder();
    let partial = '';
    for await (const chunk of stream) {
        const lines = (partial + (typeof chunk === 'string' ? chunk : decoder.decode(chunk, { stream: true }))).split('\n');
        partial = lines.pop() ?? '';
        for (const line of lines) {
            const event = parsed(line); // an empty line only says that it is still at work
            if (!event) continue;
            const { type, ...content } = event;
            if (type === 'output') listener.onOutput?.(content.line);
            else if (type === 'progress') listener.onProgress?.(content);
            else if (type === 'result') return content as Result;
            else if (type === 'error') {
                const error = Object.assign(new Error(content.message), content.sessions ? { sessions: content.sessions } : {});
                error.name = content.name ?? 'Error';
                throw error;
            }
        }
    }
    throw new Error('The install ended without a result');
}

/** Asks the supervisor for an install (`r`, `python`, `python-environment`) and follows it to its result. */
export async function install<Result, Progress = never>(address: SupervisorAddress, what: string, request: object, listener: InstallListener<Progress>): Promise<Result> {
    const response = await send(address, 'POST', `/installs/${what}`, request);
    if (response.statusCode !== 200) throw new Error(problemOf(response.statusCode ?? 0, parsed(await textOf(response))));
    return followInstall<Result, Progress>(response, listener);
}
