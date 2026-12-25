import assert from "node:assert/strict";
import {execFile} from "node:child_process";
import net from "node:net";
import {promisify} from "node:util";
import {Fixture, refusedPort, Suite} from "../framework/index.ts";
import type {FtpServer, IsolatedNetwork, ProxyKind, ProxyServer, SshServer} from "../framework/index.ts";

const proxyKinds: ProxyKind[] = ["socks5", "http"];
const socksVersion = 5;
const socksNoLogin = 0;
const socksLogin = 2;
const socksNoAcceptableMethod = 0xff;
const socksConnect = 1;
const socksAddressIpv4 = 1;
const socksAddressName = 3;
const socksAddressIpv6 = 4;
const socksSucceeded = 0;
const socksNotAllowed = 2;
const socksLoginVersion = 1;
const extendedPassivePort = /\(\|\|\|(\d+)\|\)/;

const execute = promisify(execFile);

/** A connection whose bytes the test takes in pieces, also those that arrived with an earlier piece. */
class Connection {
    readonly socket: net.Socket;
    private buffered = Buffer.alloc(0);
    private closed = false;
    private wake: () => void = () => {};

    constructor(socket: net.Socket) {
        this.socket = socket;
        socket.on("data", (data: Buffer) => {
            this.buffered = Buffer.concat([this.buffered, data]);
            this.wake();
        });
        socket.on("close", () => {
            this.closed = true;
            this.wake();
        });
        socket.on("error", () => socket.destroy());
    }

    static open(host: string, port: number): Promise<Connection> {
        const socket = net.connect({host, port});
        return new Promise((resolve, reject) =>
            socket.once("connect", () => resolve(new Connection(socket))).once("error", reject),
        );
    }

    /** The bytes up to the end the function finds, which tells how many bytes belong to the piece. */
    private async take(end: (buffered: Buffer) => number | undefined): Promise<Buffer> {
        let length = end(this.buffered);
        while (length === undefined) {
            if (this.closed)
                throw new Error(`the connection closed after "${this.buffered.toString("latin1")}"`);
            await new Promise<void>((resolve) => (this.wake = resolve));
            length = end(this.buffered);
        }
        const piece = this.buffered.subarray(0, length);
        this.buffered = this.buffered.subarray(length);
        return piece;
    }

    bytes(count: number): Promise<Buffer> {
        return this.take((buffered) => (buffered.length >= count ? count : undefined));
    }

    async through(text: string): Promise<string> {
        const piece = await this.take((buffered) => {
            const at = buffered.indexOf(text);
            return at < 0 ? undefined : at + text.length;
        });
        return piece.toString("latin1");
    }

    /** Everything until the other end closes. */
    rest(): Promise<Buffer> {
        return this.take((buffered) => (this.closed ? buffered.length : undefined));
    }

    write(data: string | Buffer): void {
        this.socket.write(data);
    }
}

interface Login {
    user: string;
    password: string;
}

function socksAddress(host: string): Buffer {
    const family = net.isIP(host);
    if (family === 4)
        return Buffer.from([socksAddressIpv4, ...host.split(".").map(Number)]);
    if (family !== 0)
        throw new Error(`the test client takes no IPv6 address, got ${host}`);
    const name = Buffer.from(host, "utf8");
    return Buffer.concat([Buffer.from([socksAddressName, name.length]), name]);
}

/** The address and port the proxy bound for the tunnel, which the test does not need. */
async function skipBoundAddress(connection: Connection, addressType: number): Promise<void> {
    const fixedLengths = new Map([
        [socksAddressIpv4, 4],
        [socksAddressIpv6, 16],
    ]);
    const length = fixedLengths.get(addressType) ?? (await connection.bytes(1))[0] ?? 0;
    await connection.bytes(length + 2);
}

async function socksHandshake(connection: Connection, target: {host: string; port: number}, login?: Login): Promise<void> {
    connection.write(Buffer.from([socksVersion, 1, login === undefined ? socksNoLogin : socksLogin]));
    const [, method] = await connection.bytes(2);
    if (method === socksNoAcceptableMethod)
        throw new Error("the SOCKS5 proxy took none of the methods");
    if (method === socksLogin && login !== undefined) {
        const user = Buffer.from(login.user, "latin1");
        const password = Buffer.from(login.password, "latin1");
        connection.write(Buffer.concat([Buffer.from([socksLoginVersion, user.length]), user, Buffer.from([password.length]), password]));
        const [, status] = await connection.bytes(2);
        if (status !== socksSucceeded)
            throw new Error(`the SOCKS5 proxy refused the login with ${status}`);
    }
    const port = Buffer.alloc(2);
    port.writeUInt16BE(target.port);
    connection.write(Buffer.concat([Buffer.from([socksVersion, socksConnect, 0]), socksAddress(target.host), port]));
    const [, reply, , addressType] = await connection.bytes(4);
    await skipBoundAddress(connection, addressType ?? 0);
    if (reply !== socksSucceeded)
        throw new Error(`the SOCKS5 proxy answered the connect with reply ${reply}`);
}

async function httpHandshake(connection: Connection, target: {host: string; port: number}, login?: Login): Promise<void> {
    const authority = `${target.host}:${target.port}`;
    const authorization =
        login === undefined
            ? ""
            : `Proxy-Authorization: Basic ${Buffer.from(`${login.user}:${login.password}`).toString("base64")}\r\n`;
    connection.write(`CONNECT ${authority} HTTP/1.1\r\nHost: ${authority}\r\n${authorization}\r\n`);
    const head = await connection.through("\r\n\r\n");
    const status = head.split(" ")[1];
    if (status !== "200")
        throw new Error(`the HTTP proxy answered the CONNECT with ${status}`);
}

/** A connection to the target through the proxy, the proxy's answers taken. */
async function tunnel(proxy: ProxyServer, target: {host: string; port: number}, login?: Login): Promise<Connection> {
    const connection = await Connection.open(proxy.host, proxy.port);
    try {
        if (proxy.kind === "socks5")
            await socksHandshake(connection, target, login);
        else
            await httpHandshake(connection, target, login);
    } catch (error) {
        connection.socket.destroy();
        throw error;
    }
    return connection;
}

/** The last line of the next FTP reply, the lines of a reply of several before it taken too. */
async function ftpReply(connection: Connection): Promise<string> {
    let line = await connection.through("\r\n");
    while (!/^\d{3} /.test(line))
        line = await connection.through("\r\n");
    return line.trimEnd();
}

async function ftpCommand(connection: Connection, command: string): Promise<string> {
    connection.write(`${command}\r\n`);
    return ftpReply(connection);
}

function loginOf(proxy: ProxyServer): Login {
    return {user: proxy.user, password: proxy.password};
}

/** An isolated network of the test with one SSH server on it. */
class IsolatedSshServer extends Fixture {
    network!: IsolatedNetwork;
    server!: SshServer;

    override async setup(): Promise<void> {
        this.network = await this.createIsolatedNetwork();
        this.server = await this.startSshServer({network: this.network});
    }

    async greetingThrough(proxy: ProxyServer, host: string, login?: Login): Promise<string> {
        const connection = await tunnel(proxy, {host, port: this.server.port}, login);
        try {
            return await connection.through("\r\n");
        } finally {
            connection.socket.destroy();
        }
    }
}

new Suite("Proxy servers").define((suite) => {
    for (const kind of proxyKinds) {
        suite.test(IsolatedSshServer, `${kind}: reaches the isolated server by name and by address`, async (fixture) => {
            const proxy = await fixture.startProxyServer({kind, network: fixture.network});
            assert.match(await fixture.greetingThrough(proxy, fixture.server.hostName), /^SSH-2\.0-/);
            assert.match(await fixture.greetingThrough(proxy, fixture.server.host), /^SSH-2\.0-/);
        });

        suite.test(IsolatedSshServer, `${kind}: with a login lets only that login through`, async (fixture) => {
            const proxy = await fixture.startProxyServer({kind, network: fixture.network, login: true});
            const host = fixture.server.hostName;
            await assert.rejects(fixture.greetingThrough(proxy, host), kind === "socks5" ? /none of the methods/ : / 407$/);
            await assert.rejects(
                fixture.greetingThrough(proxy, host, {...loginOf(proxy), password: "wrong"}),
                kind === "socks5" ? /refused the login/ : / 407$/,
            );
            assert.match(await fixture.greetingThrough(proxy, host, loginOf(proxy)), /^SSH-2\.0-/);
        });

        suite.test(IsolatedSshServer, `${kind}: refuses a tunnel to port ${refusedPort}`, async (fixture) => {
            const proxy = await fixture.startProxyServer({kind, network: fixture.network});
            const target = {host: fixture.server.hostName, port: refusedPort};
            const refusal = kind === "socks5" ? new RegExp(`reply ${socksNotAllowed}$`) : / 403$/;
            await assert.rejects(tunnel(proxy, target), refusal);
        });

        suite.test(Fixture, `${kind}: an FTP listing goes through the proxy`, async (fixture) => {
            const network = await fixture.createIsolatedNetwork();
            // vsftpd takes a data connection only from the address of the control connection.
            const server: FtpServer = await fixture.startFtpServer({kind: "vsftpd", network});
            const proxy = await fixture.startProxyServer({kind, network, login: true});
            await server.writeFile(`${server.homeDirectory}/listed.txt`, "listed");
            const control = await tunnel(proxy, {host: server.hostName, port: server.port}, loginOf(proxy));
            assert.match(await ftpReply(control), /^220 /);
            assert.match(await ftpCommand(control, `USER ${server.user}`), /^331 /);
            assert.match(await ftpCommand(control, `PASS ${server.password}`), /^230 /);
            const passive = extendedPassivePort.exec(await ftpCommand(control, "EPSV"));
            assert.ok(passive, "the server named no passive port");
            const data = await tunnel(proxy, {host: server.hostName, port: Number(passive[1])}, loginOf(proxy));
            assert.match(await ftpCommand(control, "NLST"), /^150 /);
            assert.equal((await data.rest()).toString("latin1"), "listed.txt\r\n");
            assert.match(await ftpReply(control), /^226 /);
            control.socket.destroy();
        });
    }

    suite.test(IsolatedSshServer, "a second server whose name gives the same host name is refused", async (fixture) => {
        await assert.rejects(
            fixture.startSshServer({network: fixture.network, name: fixture.server.hostName.toUpperCase()}),
            /too close/,
        );
    });

    suite.test(IsolatedSshServer, "removing the network takes the containers still on it", async (fixture) => {
        await fixture.network.remove();
        await assert.rejects(fixture.server.run(["true"]));
        await assert.rejects(execute("docker", ["network", "inspect", fixture.network.name]));
        await assert.rejects(execute("docker", ["network", "inspect", fixture.network.outsideName]));
    });

    suite.test(IsolatedSshServer, "the host keys of an isolated server name its host name", async (fixture) => {
        const lines = (await fixture.server.knownHostsLines()).trim().split("\n");
        assert.ok(lines.length > 0);
        for (const line of lines)
            assert.match(line, new RegExp(`^${fixture.server.hostName} ssh-\\S+ \\S+$`));
    });
});
