// A TCP relay in front of a server of the test. The application connects to the relay instead of the server, and
// the test decides what gets through: everything, nothing for now, or nothing any more. That makes a server that
// does not answer, one that answers late and one that goes away, at the moment the test picks.
import net from "node:net";
import {TimeoutError} from "./utility.ts";

const loopbackAddress = "127.0.0.1";
const defaultWaitTimeoutMilliseconds = 5_000;

/** Where a relay passes its connections on to. An SshServer is one. */
export interface RelayTarget {
    readonly host: string;
    readonly port: number;
}

export interface RelayOptions {
    target: RelayTarget;
    /** Tells the relays of a test apart, in messages. */
    name?: string;
}

export const defaultRelayName = "relay";

/** One connection to the relay with its counterpart to the target. */
class RelayedConnection {
    private readonly ends: [net.Socket, net.Socket];
    /** What arrived while the relay held everything back, in the order it arrived. */
    private readonly heldBack: Array<() => void> = [];
    private open = true;
    private sentToTarget = 0;

    constructor(fromClient: net.Socket, target: RelayTarget, isHeld: () => boolean, onChanged: () => void) {
        const toTarget = net.connect({host: target.host, port: target.port});
        this.ends = [fromClient, toTarget];
        const passOn = (action: () => void): void => {
            if (isHeld()) {
                this.heldBack.push(action);
                onChanged();
            } else {
                action();
            }
        };
        for (const [from, to] of [[fromClient, toTarget], [toTarget, fromClient]] as const) {
            from.on("data", (data) =>
                passOn(() => {
                    to.write(data);
                    if (from !== fromClient)
                        return;
                    this.sentToTarget += data.length;
                    onChanged();
                }),
            );
            from.on("end", () => passOn(() => to.end()));
            // An end that broke is gone for the other one as well, once that is let through.
            from.on("error", () => passOn(() => to.destroy()));
        }
        fromClient.on("close", () => {
            this.open = false;
            onChanged();
        });
    }

    /** The bytes passed on from whoever connected to the target. */
    get bytesToTarget(): number {
        return this.sentToTarget;
    }

    /** How much is kept back right now, in pieces as they arrived from either end. */
    get heldBackCount(): number {
        return this.heldBack.length;
    }

    /** Whether whoever connected to the relay still holds the connection. */
    get isOpen(): boolean {
        return this.open;
    }

    release(): void {
        for (const action of this.heldBack.splice(0))
            action();
    }

    drop(): void {
        this.heldBack.length = 0;
        for (const end of this.ends)
            end.destroy();
    }
}

export class Relay {
    readonly name: string;
    readonly host: string = loopbackAddress;
    private readonly target: RelayTarget;
    private server: net.Server | null = null;
    private listeningPort: number | null = null;
    private readonly connections: RelayedConnection[] = [];
    private readonly changeListeners = new Set<() => void>();
    private held = false;
    private stoppedForGood = false;

    /** Creates a relay and starts it. */
    static async start(options: RelayOptions): Promise<Relay> {
        const relay = new Relay(options);
        await relay.start();
        return relay;
    }

    constructor(options: RelayOptions) {
        this.name = options.name ?? defaultRelayName;
        this.target = options.target;
    }

    /** Listens on a free port of the loopback interface and passes everything on, until the test says otherwise. */
    async start(): Promise<void> {
        if (this.stoppedForGood)
            throw new Error(`${this.name} was stopped for good, it cannot start again`);
        if (this.running)
            throw new Error(`${this.name} is running already`);
        const server = net.createServer((socket) => this.accept(socket));
        await new Promise<void>((resolve, reject) => {
            server.once("error", reject);
            server.listen(0, loopbackAddress, resolve);
        });
        this.server = server;
        this.listeningPort = (server.address() as net.AddressInfo).port;
        this.held = false;
    }

    /** Ends every connection and stops listening. */
    async stop(): Promise<void> {
        const server = this.server;
        if (server === null)
            return;
        this.server = null;
        this.listeningPort = null;
        this.drop();
        await new Promise<void>((resolve) => server.close(() => resolve()));
    }

    /** Stops the relay and lets it start no more. A fixture does that with its relays when its test is over. */
    async stopForGood(): Promise<void> {
        this.stoppedForGood = true;
        await this.stop();
    }

    get running(): boolean {
        return this.server !== null;
    }

    get port(): number {
        if (this.listeningPort === null)
            throw new Error(`${this.name} is not running`);
        return this.listeningPort;
    }

    /**
     * From now on nothing gets through, in neither direction. Connections are still taken, and what arrives is kept:
     * to whoever connects, the server says nothing.
     */
    hold(): void {
        this.held = true;
    }

    /** Lets through what was kept, in its order, and everything after it. */
    release(): void {
        this.held = false;
        for (const connection of this.connections)
            connection.release();
    }

    /** Ends every connection at once, with what was kept for it: to whoever is connected, the server went away. */
    drop(): void {
        for (const connection of this.connections)
            connection.drop();
    }

    /** How many connections the relay took since its start, open or not. */
    get connectionCount(): number {
        return this.connections.length;
    }

    /** How many of them whoever connected still holds. */
    get openConnectionCount(): number {
        return this.connections.filter((connection) => connection.isOpen).length;
    }

    /** How much the held relay keeps back right now, in pieces as they arrived. */
    get heldBackCount(): number {
        return this.connections.reduce((count, connection) => count + connection.heldBackCount, 0);
    }

    /** The bytes passed on to the target since the relay started, from all connections. */
    get bytesToTarget(): number {
        return this.connections.reduce((bytes, connection) => bytes + connection.bytesToTarget, 0);
    }

    /** Waits until the relay passed that many bytes on to the target since its start. */
    waitForBytesToTarget(bytes: number, timeoutMilliseconds: number = defaultWaitTimeoutMilliseconds): Promise<void> {
        return this.waitUntil(() => this.bytesToTarget >= bytes, `${bytes} bytes to the target`, timeoutMilliseconds);
    }

    /** Waits until the held relay keeps back that many pieces: whoever is connected sent something meanwhile. */
    waitForHeldBack(count: number, timeoutMilliseconds: number = defaultWaitTimeoutMilliseconds): Promise<void> {
        return this.waitUntil(() => this.heldBackCount >= count, `${count} piece(s) held back`, timeoutMilliseconds);
    }

    /** Waits until the relay took that many connections since its start. */
    waitForConnections(count: number, timeoutMilliseconds: number = defaultWaitTimeoutMilliseconds): Promise<void> {
        return this.waitUntil(() => this.connectionCount >= count, `${count} connection(s)`, timeoutMilliseconds);
    }

    /** Waits until no connection is open any more: everyone who connected has let go. */
    waitForNoOpenConnection(timeoutMilliseconds: number = defaultWaitTimeoutMilliseconds): Promise<void> {
        return this.waitUntil(() => this.openConnectionCount === 0, "all connections to end", timeoutMilliseconds);
    }

    private accept(socket: net.Socket): void {
        this.connections.push(new RelayedConnection(socket, this.target, () => this.held, () => this.changed()));
        this.changed();
    }

    private changed(): void {
        for (const listener of [...this.changeListeners])
            listener();
    }

    private timeoutOf(what: string, timeoutMilliseconds: number): TimeoutError {
        const state = `it took ${this.connectionCount} connection(s), ${this.openConnectionCount} of them open`;
        return new TimeoutError(`${this.name} waited ${timeoutMilliseconds} ms for ${what}, ${state}`);
    }

    private waitUntil(reached: () => boolean, what: string, timeoutMilliseconds: number): Promise<void> {
        return new Promise((resolve, reject) => {
            const finish = (outcome: () => void): void => {
                clearTimeout(timer);
                this.changeListeners.delete(check);
                outcome();
            };
            const check = (): void => {
                if (reached())
                    finish(resolve);
            };
            const timer = setTimeout(
                () => finish(() => reject(this.timeoutOf(what, timeoutMilliseconds))),
                timeoutMilliseconds,
            );
            this.changeListeners.add(check);
            check();
        });
    }
}
