// An OpenSSH server in a docker container, new for the test that starts it: its own host key, its own port on the
// loopback interface, and a key pair of the test that may log in. The image is in containers/openssh.
import {execFile, execFileSync} from "node:child_process";
import fs from "node:fs";
import net from "node:net";
import path from "node:path";
import {promisify} from "node:util";
import {Container} from "./container.ts";
import {containersRoot} from "./paths.ts";
import {sleep, TimeoutError} from "./utility.ts";

const image = "nui-sftp-system-test-openssh";
const imageDirectory = path.join(containersRoot, "openssh");
const sshPort = 22;
/** As the Dockerfile creates them. */
const user = "test";
const password = "test";
/** The image's start script lets this public key log in. */
const authorizedKeyVariable = "AUTHORIZED_KEY";
/** The image's start script makes this the .profile of the user. */
const loginScriptVariable = "LOGIN_SCRIPT";
const keyFileName = "id_ed25519";
const keyType = "ed25519";
const bannerStart = "SSH-";
const bannerAttemptMilliseconds = 200;
const readinessPollMilliseconds = 20;
const defaultStartupTimeoutMilliseconds = 20_000;

const execute = promisify(execFile);

export interface SshServerOptions {
    /** Where the server keeps the key pair of the test. */
    directory: string;
    /** Tells the servers of a test apart, in messages and file names. */
    name?: string;
    /**
     * Shell commands that every login shell of the user runs first, so also the shell of a terminal. A command that
     * is run over SSH and the file transfer do not run them.
     */
    loginScript?: string;
    startupTimeoutMilliseconds?: number;
}

export const defaultSshServerName = "ssh-server";

/** Resolves whether something on the port greets like an SSH server within the time of one attempt. */
function greetsAsSshServer(host: string, port: number): Promise<boolean> {
    return new Promise((resolve) => {
        const socket = net.connect({host, port});
        const finish = (greeted: boolean): void => {
            socket.destroy();
            resolve(greeted);
        };
        socket.setTimeout(bannerAttemptMilliseconds, () => finish(false));
        socket.once("data", (data) => finish(data.toString("latin1").startsWith(bannerStart)));
        socket.once("error", () => finish(false));
        socket.once("close", () => finish(false));
    });
}

export class SshServer {
    readonly name: string;
    readonly user: string = user;
    readonly password: string = password;
    /** A private key without a passphrase that logs in as the user. */
    readonly privateKeyFile: string;
    private readonly loginScript: string | undefined;
    private readonly startupTimeoutMilliseconds: number;
    private container: Container | null = null;
    /** A stop that arrives while a start is under way ends that start. */
    private stopRequested = false;
    private stoppedForGood = false;

    /** Creates a server and starts it. */
    static async start(options: SshServerOptions): Promise<SshServer> {
        const server = new SshServer(options);
        await server.start();
        return server;
    }

    constructor(options: SshServerOptions) {
        this.name = options.name ?? defaultSshServerName;
        this.privateKeyFile = path.join(options.directory, keyFileName);
        this.loginScript = options.loginScript;
        this.startupTimeoutMilliseconds = options.startupTimeoutMilliseconds ?? defaultStartupTimeoutMilliseconds;
    }

    /** Starts a new container and resolves once its SSH server greets. */
    async start(): Promise<void> {
        if (this.stoppedForGood)
            throw new Error(`${this.name} was stopped for good, it cannot start again`);
        if (this.running)
            throw new Error(`${this.name} is running already`);
        this.stopRequested = false;
        const container = await Container.start({
            image,
            imageDirectory,
            port: sshPort,
            environment: {
                [authorizedKeyVariable]: this.createKeyPair(),
                ...(this.loginScript === undefined ? {} : {[loginScriptVariable]: this.loginScript}),
            },
        });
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

    /** The public key that belongs to privateKeyFile. */
    get publicKeyFile(): string {
        return `${this.privateKeyFile}.pub`;
    }

    /**
     * The host keys of the server as lines of a known_hosts file. Rejects when the server shows none.
     *
     * @param address Where the keys are asked for and what the lines name, when sessions reach the server by another
     *        address than its own.
     */
    async knownHostsLines(address: {host: string; port: number} = this): Promise<string> {
        const {stdout, stderr} = await execute("ssh-keyscan", ["-p", String(address.port), address.host]);
        // ssh-keyscan succeeds also when it got no key.
        if (!stdout.split("\n").some((line) => line !== "" && !line.startsWith("#")))
            throw new Error(`ssh-keyscan got no host key from ${this.name}: ${stderr.trim() || "it said nothing"}`);
        return stdout;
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

    /** The home directory of the user on the server. */
    get homeDirectory(): string {
        return `/home/${this.user}`;
    }

    /** The log of the SSH server. */
    async output(): Promise<string> {
        return this.runningContainer().output();
    }

    private runningContainer(): Container {
        if (this.container === null)
            throw new Error(`${this.name} is not running`);
        return this.container;
    }

    /** Makes the key pair of the test and returns the public key. */
    private createKeyPair(): string {
        fs.mkdirSync(path.dirname(this.privateKeyFile), {recursive: true});
        for (const file of [this.privateKeyFile, this.publicKeyFile])
            fs.rmSync(file, {force: true});
        execFileSync("ssh-keygen", ["-q", "-t", keyType, "-N", "", "-C", this.name, "-f", this.privateKeyFile]);
        return fs.readFileSync(this.publicKeyFile, "utf8").trim();
    }

    private async waitUntilReady(container: Container): Promise<void> {
        const deadline = Date.now() + this.startupTimeoutMilliseconds;
        let ready = await greetsAsSshServer(container.host, container.port);
        while (!ready && container.running && Date.now() < deadline) {
            await sleep(readinessPollMilliseconds);
            ready = await greetsAsSshServer(container.host, container.port);
        }
        if (ready)
            return;
        if (!container.running)
            throw new Error(`${this.name} was stopped during its start`);
        const output = await container.output().catch((error: Error) => error.message);
        await this.stop();
        throw new TimeoutError(`${this.name} did not greet within ${this.startupTimeoutMilliseconds} ms, its output:\n${output}`);
    }
}
