// A server in a docker container, new for the test that starts it, with a user that logs in and whose files a test
// writes and reads in the container. SshServer and FtpServer are the kinds.
import net from "node:net";
import {Container} from "./container.ts";
import type {ContainerOptions} from "./container.ts";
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
    startupTimeoutMilliseconds?: number;
}

/** Resolves whether something on the port greets that way within the time of one attempt. */
function greetsWith(host: string, port: number, greeting: string): Promise<boolean> {
    return new Promise((resolve) => {
        const socket = net.connect({host, port});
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

export abstract class ContainerServer {
    readonly name: string;
    readonly user: string;
    readonly password: string;
    private readonly greeting: string;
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
        const container = await Container.start(this.containerOptions());
        if (this.stopRequested) {
            await container.stop();
            throw new Error(`${this.name} was stopped during its start`);
        }
        this.container = container;
        await this.waitUntilReady(container);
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

    /** The names in the directory at the absolute path on the server, hidden ones too. */
    async fileNames(directory: string): Promise<string[]> {
        const listed = (await this.runningContainer().run(["ls", "-A", directory], {user: this.user})).toString("utf8");
        return listed.split("\n").filter((name) => name !== "");
    }

    /** Sets the mode of the file at the absolute path on the server, like "444". */
    async changeMode(file: string, mode: string): Promise<void> {
        await this.runningContainer().run(["chmod", mode, file], {user: this.user});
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

    private async waitUntilReady(container: Container): Promise<void> {
        const deadline = Date.now() + this.startupTimeoutMilliseconds;
        let ready = await greetsWith(container.host, container.port, this.greeting);
        while (!ready && container.running && Date.now() < deadline) {
            await sleep(readinessPollMilliseconds);
            ready = await greetsWith(container.host, container.port, this.greeting);
        }
        if (ready)
            return;
        if (!container.running)
            throw new Error(`${this.name} was stopped during its start`);
        const output = await container.output();
        await this.stop();
        const where = `${container.host}:${container.port}`;
        const reach = container.ownAddress ? " (the container's own address: does the host reach the docker bridge?)" : "";
        throw new TimeoutError(
            `${this.name} did not greet at ${where}${reach} within ${this.startupTimeoutMilliseconds} ms, its output:\n${output}`,
        );
    }
}
