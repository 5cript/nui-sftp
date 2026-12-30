// A DevTools protocol connection to the page of an application. CEF and WebView2 both speak the protocol.
import {sleep, TimeoutError} from "./utility.ts";

/** Where the DevTools port of an application is reached. */
export const devToolsAddress = "127.0.0.1";
const pageTargetType = "page";
const devToolsPagePrefix = "devtools://";
const targetPollMilliseconds = 5;
/** A port that takes the connection and then says nothing is asked again after this. */
const targetAttemptMilliseconds = 1_000;

interface Target {
    type: string;
    url: string;
    webSocketDebuggerUrl: string;
}

interface PendingCommand {
    method: string;
    resolve(result: unknown): void;
    reject(error: Error): void;
}

interface Message {
    id?: number;
    method?: string;
    params?: unknown;
    result?: unknown;
    error?: {message: string};
}

export type EventListener = (parameters: any) => void;

export interface ConnectOptions {
    port: number;
    timeoutMilliseconds: number;
    /** Lets the wait for the page end early once the application is gone. */
    isAlive: () => boolean;
}

/** A command the page refused. */
export class ProtocolError extends Error {
    readonly method: string;

    constructor(method: string, message: string) {
        super(`${method}: ${message}`);
        this.name = "ProtocolError";
        this.method = method;
    }
}

/** Nothing when the port does not answer in time, also not within the time of one attempt. */
async function findPageTarget(port: number, deadline: number): Promise<Target | null> {
    const patience = Math.max(1, Math.min(targetAttemptMilliseconds, deadline - Date.now()));
    try {
        const response = await fetch(`http://${devToolsAddress}:${port}/json/list`, {signal: AbortSignal.timeout(patience)});
        const targets = (await response.json()) as Target[];
        return targets.find((target) => target.type === pageTargetType && !target.url.startsWith(devToolsPagePrefix)) ?? null;
    } catch {
        return null;
    }
}

async function waitForPageTarget(options: ConnectOptions, deadline: number): Promise<Target> {
    let target = await findPageTarget(options.port, deadline);
    while (target === null && options.isAlive() && Date.now() < deadline) {
        await sleep(targetPollMilliseconds);
        target = await findPageTarget(options.port, deadline);
    }
    if (target !== null)
        return target;
    const reason = options.isAlive() ? `within ${options.timeoutMilliseconds} ms` : "and the application has exited";
    throw new TimeoutError(`no page on DevTools port ${options.port} ${reason}`);
}

function openSocket(url: string, timeoutMilliseconds: number): Promise<WebSocket> {
    return new Promise((resolve, reject) => {
        const socket = new WebSocket(url);
        const timer = setTimeout(() => {
            socket.close();
            reject(new TimeoutError(`${url} did not open within ${timeoutMilliseconds} ms`));
        }, timeoutMilliseconds);
        socket.onopen = () => {
            clearTimeout(timer);
            resolve(socket);
        };
        socket.onerror = () => {
            clearTimeout(timer);
            reject(new Error(`cannot open ${url}`));
        };
    });
}

export class DevToolsConnection {
    private readonly socket: WebSocket;
    private readonly pending = new Map<number, PendingCommand>();
    private readonly listeners = new Map<string, Set<EventListener>>();
    private nextId = 1;
    /** Why no command gets through any more, null while the connection is open. */
    private closedBy: Error | null = null;

    /** Connects to the page of the application, waiting for the page to exist. The timeout is for all of it. */
    static async connect(options: ConnectOptions): Promise<DevToolsConnection> {
        const deadline = Date.now() + options.timeoutMilliseconds;
        const target = await waitForPageTarget(options, deadline);
        return new DevToolsConnection(await openSocket(target.webSocketDebuggerUrl, Math.max(0, deadline - Date.now())));
    }

    private constructor(socket: WebSocket) {
        this.socket = socket;
        socket.onmessage = (event) => this.receive(JSON.parse(String(event.data)) as Message);
        socket.onclose = () => this.fail(new Error("the DevTools connection closed, the application has probably exited"));
    }

    /** Whether the connection closed, no command gets through any more. */
    get closed(): boolean {
        return this.closedBy !== null;
    }

    /** Sends a command and resolves its result. A command the page refuses rejects with a ProtocolError. */
    send<Result = any>(method: string, parameters: object = {}): Promise<Result> {
        if (this.closedBy !== null)
            return Promise.reject(new Error(`${method}: ${this.closedBy.message}`));
        return new Promise<Result>((resolve, reject) => {
            const id = this.nextId++;
            this.pending.set(id, {method, resolve: resolve as (result: unknown) => void, reject});
            this.socket.send(JSON.stringify({id, method, params: parameters}));
        });
    }

    /** Listens to a protocol event. Returns a function that removes the listener. */
    on(eventName: string, listener: EventListener): () => void {
        const listeners = this.listeners.get(eventName) ?? new Set<EventListener>();
        this.listeners.set(eventName, listeners);
        listeners.add(listener);
        return () => listeners.delete(listener);
    }

    close(): void {
        this.abandon(new Error("the DevTools connection was closed"));
    }

    /** Closes the connection because the page is of no use any more: every command, waiting or new, rejects with that. */
    abandon(reason: Error): void {
        if (this.closedBy !== null)
            return;
        this.socket.onclose = null;
        this.socket.close();
        this.fail(reason);
    }

    private receive(message: Message): void {
        if (message.id === undefined) {
            for (const listener of [...(this.listeners.get(message.method ?? "") ?? [])])
                listener(message.params);
            return;
        }
        const command = this.pending.get(message.id);
        if (command === undefined)
            return;
        this.pending.delete(message.id);
        if (message.error !== undefined)
            command.reject(new ProtocolError(command.method, message.error.message));
        else
            command.resolve(message.result);
    }

    private fail(error: Error): void {
        this.closedBy = error;
        for (const command of this.pending.values())
            command.reject(error);
        this.pending.clear();
    }
}
