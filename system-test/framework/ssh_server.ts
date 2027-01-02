// An OpenSSH server in a docker container, new for the test that starts it: its own host key, its own port on the
// loopback interface, and a key pair of the test that may log in. The image is in containers/openssh.
import {execFile, execFileSync} from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import {promisify} from "node:util";
import type {ContainerOptions} from "./container.ts";
import {ContainerServer} from "./container_server.ts";
import type {IsolatedNetwork} from "./network.ts";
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
/** With it the image's start script takes the extension away that copies files on the server. */
const withoutServerSideCopyVariable = "WITHOUT_SERVER_SIDE_COPY";
const keyFileName = "id_ed25519";
const keyType = "ed25519";
const bannerStart = "SSH-";

/** The server has no file transfer while this file is in the home of the user. */
const noFileTransferFile = "no-file-transfer";
/** The options of the key that logs in: every command goes through this one, a terminal asks for none. */
const switchableFileTransfer = `command="if [ -e ${noFileTransferFile} ] && [ -n \\"$SSH_ORIGINAL_COMMAND\\" ]; then exit 1; fi; \${SSH_ORIGINAL_COMMAND:-sh -l}"`;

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
    /** Whether the server can copy files itself, as OpenSSH does since 9.0. It can unless a test says no. */
    copiesFiles?: boolean;
    startupTimeoutMilliseconds?: number;
    /** Puts the server on the network alone, where only its proxies reach it. */
    network?: IsolatedNetwork;
}

export const defaultSshServerName = "ssh-server";

export class SshServer extends ContainerServer {
    /** A private key without a passphrase that logs in as the user. */
    readonly privateKeyFile: string;
    private readonly loginScript: string | undefined;
    private readonly copiesFiles: boolean;

    constructor(options: SshServerOptions) {
        super({
            name: options.name ?? defaultSshServerName,
            user,
            password,
            greeting: bannerStart,
            startupTimeoutMilliseconds: options.startupTimeoutMilliseconds,
            network: options.network,
        });
        this.privateKeyFile = path.join(options.directory, keyFileName);
        this.loginScript = options.loginScript;
        this.copiesFiles = options.copiesFiles ?? true;
    }

    /** The public key that belongs to privateKeyFile. */
    get publicKeyFile(): string {
        return `${this.privateKeyFile}.pub`;
    }

    /**
     * The host keys of the server as lines of a known_hosts file. Rejects when the server shows none.
     *
     * @param address Where the keys are asked for and what the lines name, when sessions reach the server by another
     *        address than its own. On an isolated network the lines name it, its host name without one, and the
     *        keys come from the container.
     */
    async knownHostsLines(address?: {host: string; port: number}): Promise<string> {
        if (this.network !== undefined)
            return this.knownHostsLinesFromContainer(address ?? {host: this.hostName, port: this.port});
        const {host, port} = address ?? this;
        const {stdout, stderr} = await execute("ssh-keyscan", ["-p", String(port), host]);
        // ssh-keyscan succeeds also when it got no key.
        if (!stdout.split("\n").some((line) => line !== "" && !line.startsWith("#")))
            throw new Error(`ssh-keyscan got no host key from ${this.name}: ${stderr.trim() || "it said nothing"}`);
        return stdout;
    }

    /** Lets switchFileTransfer() work for the logins from now on. */
    async makeFileTransferSwitchable(): Promise<void> {
        const file = `${this.homeDirectory}/.ssh/authorized_keys`;
        await this.writeFile(file, `${switchableFileTransfer} ${await this.readFile(file)}`);
    }

    /** Has the server offer file transfer or refuse it, like one without an SFTP server. */
    async switchFileTransfer(isOffered: boolean): Promise<void> {
        await this.run([isOffered ? "rm" : "touch", `${this.homeDirectory}/${noFileTransferFile}`]);
    }

    private async knownHostsLinesFromContainer({host, port}: {host: string; port: number}): Promise<string> {
        const keys = (await this.run(["sh", "-c", "cat /etc/ssh/ssh_host_*_key.pub"])).toString("utf8");
        const name = port === sshPort ? host : `[${host}]:${port}`;
        const lines = keys.split("\n").filter((line) => line !== "");
        if (lines.length === 0)
            throw new Error(`${this.name} has no host key`);
        // A public key file ends with its comment, a known_hosts line with the key.
        return lines.map((line) => `${name} ${line.split(" ").slice(0, 2).join(" ")}\n`).join("");
    }

    protected override containerOptions(): ContainerOptions {
        return {
            image,
            imageDirectory,
            port: sshPort,
            environment: {
                [authorizedKeyVariable]: this.createKeyPair(),
                ...(this.loginScript === undefined ? {} : {[loginScriptVariable]: this.loginScript}),
                ...(this.copiesFiles ? {} : {[withoutServerSideCopyVariable]: "yes"}),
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
