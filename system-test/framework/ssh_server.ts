// An OpenSSH server in a docker container, new for the test that starts it: its own host key, its own port on the
// loopback interface, and a key pair of the test that may log in. The image is in containers/openssh.
import {execFile, execFileSync} from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import {promisify} from "node:util";
import type {ContainerOptions} from "./container.ts";
import {ContainerServer} from "./container_server.ts";
import {containersRoot} from "./paths.ts";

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

export class SshServer extends ContainerServer {
    /** A private key without a passphrase that logs in as the user. */
    readonly privateKeyFile: string;
    private readonly loginScript: string | undefined;

    /** Creates a server and starts it. */
    static async start(options: SshServerOptions): Promise<SshServer> {
        const server = new SshServer(options);
        await server.start();
        return server;
    }

    constructor(options: SshServerOptions) {
        super({
            name: options.name ?? defaultSshServerName,
            user,
            password,
            greeting: bannerStart,
            startupTimeoutMilliseconds: options.startupTimeoutMilliseconds,
        });
        this.privateKeyFile = path.join(options.directory, keyFileName);
        this.loginScript = options.loginScript;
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

    protected override containerOptions(): ContainerOptions {
        return {
            image,
            imageDirectory,
            port: sshPort,
            environment: {
                [authorizedKeyVariable]: this.createKeyPair(),
                ...(this.loginScript === undefined ? {} : {[loginScriptVariable]: this.loginScript}),
            },
        };
    }

    /** Makes the key pair of the test and returns the public key. */
    private createKeyPair(): string {
        fs.mkdirSync(path.dirname(this.privateKeyFile), {recursive: true});
        for (const file of [this.privateKeyFile, this.publicKeyFile])
            fs.rmSync(file, {force: true});
        execFileSync("ssh-keygen", ["-q", "-t", keyType, "-N", "", "-C", this.name, "-f", this.privateKeyFile]);
        return fs.readFileSync(this.publicKeyFile, "utf8").trim();
    }
}
