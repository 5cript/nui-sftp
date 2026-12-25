// A server in a docker container, new for the test that starts it, with a user that logs in and whose files a test
// writes and reads in the container. SshServer, FtpServer and ProxyServer are the kinds. On an isolated network only
// the proxies of that network reach it.
import net from "node:net";
import {Container} from "./container.ts";
import type {ContainerOptions} from "./container.ts";
import type {IsolatedNetwork} from "./network.ts";
import {hostNameOf} from "./paths.ts";
import {sleep, TimeoutError} from "./utility.ts";

const greetingAttemptMilliseconds = 200;
const readinessPollMilliseconds = 20;
const defaultStartupTimeoutMilliseconds = 20_000;

export interface ContainerServerOptions {
    /** Tells the servers of a test apart, in messages and file names. */
    name: string;
    /** As the image creates them. */
    user: string;
    password: string;
    /** How the server's first bytes begin once it takes connections. */
    greeting: string;
    /** What a client sends first, for a server that does not speak first. */
    request?: string | Buffer;
    startupTimeoutMilliseconds?: number;
    /** Puts the server on the network alone, where the host does not reach it. */
    network?: IsolatedNetwork;
}

/** Resolves whether something on the port greets that way within the time of one attempt. */
function greetsWith(host: string, port: number, greeting: string, request: string | Buffer | undefined): Promise<boolean> {
    return new Promise((resolve) => {
        const socket = net.connect({host, port});
        if (request !== undefined)
            socket.once("connect", () => socket.write(request));
        const finish = (greeted: boolean): void => {
            socket.destroy();
            resolve(greeted);
        };
        socket.setTimeout(greetingAttemptMilliseconds, () => finish(false));
        socket.once("data", (data) => finish(data.toString("latin1").startsWith(greeting)));
        socket.once("error", () => finish(false));
        socket.once("close", () => finish(false));
    });
}

/** Resolves whether the server in the container greets that way, asked from inside the container. */
async function greetsInside(container: Container, port: number, greeting: string): Promise<boolean> {
    const probe = `timeout 1 nc 127.0.0.1 ${port} </dev/null | head -c ${greeting.length}`;
    try {
        return (await container.run(["sh", "-c", probe])).toString("latin1") === greeting;
    } catch {
        return false;
    }
}

export abstract class ContainerServer {
    readonly name: string;
    readonly user: string;
    readonly password: string;
    readonly network: IsolatedNetwork | undefined;
    private readonly greeting: string;
    private readonly request: string | Buffer | undefined;
    private readonly startupTimeoutMilliseconds: number;
    private container: Container | null = null;
    /** A stop that arrives while a start is under way ends that start. */
    private stopRequested = false;
    private stoppedForGood = false;

    protected constructor(options: ContainerServerOptions) {
        this.name = options.name;
        this.user = options.user;
        this.password = options.password;
        this.greeting = options.greeting;
        this.request = options.request;
        this.network = options.network;
        // Readiness on an isolated network is asked inside the container, where nothing sends the request.
        if (this.request !== undefined && this.network !== undefined)
            throw new Error(`${this.name} needs a request to answer, it cannot be on an isolated network`);
        this.startupTimeoutMilliseconds = options.startupTimeoutMilliseconds ?? defaultStartupTimeoutMilliseconds;
    }

    /** What the next container is started with. */
    protected abstract containerOptions(): ContainerOptions;

    /** Starts a new container and resolves once its server greets. */
    async start(): Promise<void> {
        if (this.stoppedForGood)
            throw new Error(`${this.name} was stopped for good, it cannot start again`);
        if (this.running)
            throw new Error(`${this.name} is running already`);
        this.stopRequested = false;
        const container = await Container.start(this.isolated(this.containerOptions()));
        if (this.stopRequested) {
            await container.stop();
            throw new Error(`${this.name} was stopped during its start`);
        }
        this.container = container;
        await this.waitUntilReady(container);
        try {
            await this.network?.refuseReachFromHost(this.name, container);
        } catch (error) {
            await this.stop();
            throw error;
        }
    }

    /** Ends the container. Everything on the server is gone with it. */
    async stop(): Promise<void> {
        this.stopRequested = true;
        await this.container?.stop();
        this.container = null;
    }

    /** Stops the server and lets it start no more. A fixture does that with its servers when its test is over. */
    async stopForGood(): Promise<void> {
        this.stoppedForGood = true;
        await this.stop();
    }

    get running(): boolean {
        return this.container !== null;
    }

    get host(): string {
        return this.runningContainer().host;
    }

    get port(): number {
        return this.runningContainer().port;
    }

    /** The name the proxies of its network know the server by. The host cannot look it up. */
    get hostName(): string {
        if (this.network === undefined)
            throw new Error(`${this.name} is on no isolated network, it has no host name`);
        return hostNameOf(this.name);
    }

    /** Writes the file at the absolute path on the server as its user, in place of what it held. */
    async writeFile(file: string, content: string | Buffer): Promise<void> {
        await this.runningContainer().run(["sh", "-c", 'cat > "$1"', "sh", file], {user: this.user, input: content});
    }

    /** The bytes of the file at the absolute path on the server. */
    readFile(file: string): Promise<Buffer> {
        return this.runningContainer().run(["cat", file], {user: this.user});
    }

    /** Deletes the file at the absolute path on the server. */
    async removeFile(file: string): Promise<void> {
        await this.runningContainer().run(["rm", file], {user: this.user});
    }

    /** Sets the mode of the file at the absolute path on the server, like "444". */
    async changeMode(file: string, mode: string): Promise<void> {
        await this.runningContainer().run(["chmod", mode, file], {user: this.user});
    }

    /** Runs a command on the server as its user, for files the helpers above cannot make: ["ln", "-s", target, link]. */
    run(commandLine: string[]): Promise<Buffer> {
        return this.runningContainer().run(commandLine, {user: this.user});
    }

    /** The home directory of the user on the server, where a login starts. */
    get homeDirectory(): string {
        return `/home/${this.user}`;
    }

    /** The log of the server. */
    async output(): Promise<string> {
        return this.runningContainer().output();
    }

    private runningContainer(): Container {
        if (this.container === null)
            throw new Error(`${this.name} is not running`);
        return this.container;
    }

    /** On an isolated network the container is there alone, at its own address. */
    private isolated(options: ContainerOptions): ContainerOptions {
        if (this.network === undefined)
            return options;
        return {...options, ownAddress: true, networks: [this.network.name], alias: this.hostName};
    }

    private greets(container: Container): Promise<boolean> {
        if (this.network !== undefined)
            return greetsInside(container, container.port, this.greeting);
        return greetsWith(container.host, container.port, this.greeting, this.request);
    }

    private async waitUntilReady(container: Container): Promise<void> {
        const deadline = Date.now() + this.startupTimeoutMilliseconds;
        let ready = await this.greets(container);
        while (!ready && container.running && Date.now() < deadline) {
            await sleep(readinessPollMilliseconds);
            ready = await this.greets(container);
        }
        if (ready)
            return;
        if (!container.running)
            throw new Error(`${this.name} was stopped during its start`);
        const output = await container.output();
        await this.stop();
        const where = `${container.host}:${container.port}${this.network === undefined ? "" : " (asked inside the container)"}`;
        const reach =
            container.ownAddress && this.network === undefined
                ? " (the container's own address: does the host reach the docker bridge?)"
                : "";
        throw new TimeoutError(
            `${this.name} did not greet at ${where}${reach} within ${this.startupTimeoutMilliseconds} ms, its output:\n${output}`,
        );
    }
}
