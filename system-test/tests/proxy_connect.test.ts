import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
    answerPasswordPrompt,
    confirmDialog,
    Fixture,
    ftpSession,
    skipOnboarding,
    sshSession,
    Suite,
    trustHostKeys,
} from "../framework/index.ts";
import type {
    Application,
    Configuration,
    FileGrid,
    FixtureClass,
    FtpServer,
    Home,
    IsolatedNetwork,
    ProxyKind,
    ProxyServer,
    Relay,
    Session,
    SessionConfiguration,
    SshServer,
} from "../framework/index.ts";
import {sleep, TimeoutError} from "../framework/utility.ts";

const sshSessionName = "ssh behind the proxy";
const ftpSessionName = "ftp behind the proxy";
const defaultModeSessionName = "with the default mode";
const environmentSessionName = "from the environment";
/** What the prompt for a proxy's password says and the prompt for a server's password does not. */
const proxyPrompt = "The proxy receives it unencrypted";
/** The frontend logs this line for each prompt it opens. */
const proxyPromptLine = /Opening password prompt for 'proxyPassword'/g;
const wrongPassword = "not the password";
const creationFailureHeader = "Session Creation Failed";
const refusedLogin = "The proxy refused the user name or password";
const transferWaitMilliseconds = 15_000;
const transferPollMilliseconds = 50;
/** More than one read or write of a transfer. */
const transferSize = 300 * 1024;

/** A proxy with a login behind a relay, which counts its connections and takes it away. */
interface RelayedProxy {
    server: ProxyServer;
    relay: Relay;
}

/** The session on the server by its host name, which only the proxies of its network look up. */
function byHostName(session: SessionConfiguration, server: SshServer | FtpServer): SessionConfiguration {
    return {...session, engine: {...session.engine, host: server.hostName, port: server.port}};
}

function withProxy(session: SessionConfiguration, proxyOptions: Record<string, unknown>): SessionConfiguration {
    return {...session, engine: {...session.engine, proxyOptions: {$ref: "default", ...proxyOptions}}};
}

/** The session with the proxy the environment variables name. */
function withProxyOfTheEnvironment(session: SessionConfiguration): SessionConfiguration {
    return withProxy(session, {mode: "Environment"});
}

/** The proxy options of a session that names the proxy and its user, so the password is asked for. */
function proxyOptionsOf({server, relay}: RelayedProxy): Record<string, unknown> {
    return {
        mode: server.kind === "socks5" ? "Socks5" : "HttpConnect",
        host: relay.host,
        port: relay.port,
        user: server.user,
    };
}

/** The value of an environment variable that names the proxy with its login. */
function proxyUrlOf({server, relay}: RelayedProxy): string {
    const scheme = server.kind === "socks5" ? "socks5h" : "http";
    return `${scheme}://${server.user}:${server.password}@${relay.host}:${relay.port}`;
}

/** Resolves once the content is there. A transfer may take a moment to give a file its final name. */
async function waitForContent(what: string, read: () => Promise<Buffer>, expected: Buffer): Promise<void> {
    const matches = async (): Promise<boolean> => (await read().catch(() => null))?.equals(expected) ?? false;
    const deadline = Date.now() + transferWaitMilliseconds;
    let arrived = await matches();
    while (!arrived && Date.now() < deadline) {
        await sleep(transferPollMilliseconds);
        arrived = await matches();
    }
    if (!arrived)
        throw new TimeoutError(`${what} did not arrive within ${transferWaitMilliseconds} ms`);
}

/** The forms in which a password could get out: as it is, and as the login of HTTP. */
function formsOf(user: string, password: string): string[] {
    return [password, Buffer.from(`${user}:${password}`).toString("base64")];
}

function filesBelow(directory: string): string[] {
    return fs
        .readdirSync(directory, {recursive: true, withFileTypes: true})
        .filter((entry) => entry.isFile())
        .map((entry) => path.join(entry.parentPath, entry.name));
}

/**
 * An application whose sessions reach their servers through proxies of an isolated network. After each test no
 * password of a proxy is in a file of the test: the application's output, its logs and its home.
 */
abstract class BehindProxies extends Fixture {
    network!: IsolatedNetwork;
    home!: Home;
    application!: Application;

    override async setup(): Promise<void> {
        this.network = await this.createIsolatedNetwork();
        await this.startServers();
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            this.configure(configuration, home);
        });
        await this.trustServers();
        this.application = await this.startApplication({home: this.home, environment: this.environment()});
    }

    override async teardown(): Promise<void> {
        // The applications write their last lines and files while they stop.
        await this.stopEverything();
        for (const file of filesBelow(this.directory))
            this.refuseProxyPasswordIn(file, fs.readFileSync(file));
    }

    protected abstract startServers(): Promise<void>;

    protected abstract configure(configuration: Configuration, home: Home): void;

    protected async trustServers(): Promise<void> {}

    protected environment(): Record<string, string> {
        return {};
    }

    protected async startRelayedProxy(kind: ProxyKind): Promise<RelayedProxy> {
        const server = await this.startProxyServer({kind, network: this.network, login: true});
        return {server, relay: await this.startRelay(server)};
    }

    /** Throws when the content shows a password of a proxy, the right or the wrong one. */
    private refuseProxyPasswordIn(what: string, content: Buffer | string): void {
        const shown = this.proxyServers
            .flatMap(({user, password}) => [...formsOf(user, password), ...formsOf(user, wrongPassword)])
            .some((form) => content.includes(form));
        assert.ok(!shown, `the password of a proxy is in ${what}`);
    }

    /** How often the application asked for the password of a proxy since its last start. */
    get proxyPromptCount(): number {
        return this.application.output().match(proxyPromptLine)?.length ?? 0;
    }

    /** Connects to the session configuration, which asks for no password of a proxy. */
    async connect(name: string): Promise<Session> {
        await this.application.sessionConfigurations.select(name);
        return this.application.connect();
    }

    /** Waits until the session failed to open, takes the dialog that tells why and resolves its text. */
    async failureOf(session: Session): Promise<string> {
        const dialog = confirmDialog(this.application);
        await session.waitUntilGone();
        await dialog.waitUntilOpen();
        const text = await dialog.text();
        await dialog.press("ok");
        assert.ok(text.includes(creationFailureHeader), text);
        this.refuseProxyPasswordIn("the dialog", text);
        return text;
    }
}

/** A session on an isolated server through a proxy that wants a login, the settings know its user. */
abstract class BehindOneProxy extends BehindProxies {
    protected abstract readonly proxyKind: ProxyKind;
    proxy!: RelayedProxy;

    /** Begins to connect and answers the prompt for the proxy's password, the first one of a connect. */
    async beginConnect(proxyPassword: string): Promise<Session> {
        const session = await this.application.sessions.beginConnect();
        await answerPasswordPrompt(this.application, proxyPassword, {about: proxyPrompt});
        return session;
    }

    /** Connects with the right passwords and resolves the session once its file explorer lists the server's files. */
    async connectCompletely(): Promise<{session: Session; fileGrid: FileGrid}> {
        const session = await this.beginConnect(this.proxy.server.password);
        await this.answerServerPrompt();
        const fileGrid = await session.fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        return {session, fileGrid};
    }

    /** Answers the prompt for the server's password, for a server that asks for one. */
    protected async answerServerPrompt(): Promise<void> {}
}

class SshBehindSocks5 extends BehindOneProxy {
    protected override readonly proxyKind = "socks5";
    server!: SshServer;

    protected override async startServers(): Promise<void> {
        [this.server, this.proxy] = await Promise.all([
            this.startSshServer({network: this.network}),
            this.startRelayedProxy(this.proxyKind),
        ]);
    }

    protected override configure(configuration: Configuration, home: Home): void {
        const session = byHostName(sshSession(home, this.server), this.server);
        configuration.sessions[sshSessionName] = withProxy(session, proxyOptionsOf(this.proxy));
    }

    protected override async trustServers(): Promise<void> {
        await trustHostKeys(this.home, this.server, {host: this.server.hostName, port: this.server.port});
    }

    /** Drops every connection to the proxy, reconnects and resolves the session that replaces the lost one. */
    async reconnected(lost: Session): Promise<Session> {
        const {relay} = this.proxy;
        // Held until the reconnect is seen, it could be over before.
        relay.hold();
        relay.drop();
        await lost.waitForConnectionLoss();
        await lost.reconnect();
        relay.release();
        await lost.waitUntilGone();
        const [session] = await this.application.sessions.list();
        assert.ok(session !== undefined, "a session replaces the lost one");
        await session.waitUntilOpen();
        return session;
    }
}

class FtpBehindHttpConnect extends BehindOneProxy {
    protected override readonly proxyKind = "http";
    server!: FtpServer;

    protected override async startServers(): Promise<void> {
        [this.server, this.proxy] = await Promise.all([
            // vsftpd takes a data connection only from the address of the control connection.
            this.startFtpServer({kind: "vsftpd", network: this.network}),
            this.startRelayedProxy(this.proxyKind),
        ]);
    }

    protected override configure(configuration: Configuration): void {
        const session = byHostName(ftpSession(this.server), this.server);
        configuration.sessions[ftpSessionName] = {
            ...withProxy(session, proxyOptionsOf(this.proxy)),
            // A queue starts paused by default, its transfers would wait.
            queueOptions: {startInPausedState: false},
        };
    }

    protected override answerServerPrompt(): Promise<void> {
        return answerPasswordPrompt(this.application, this.server.password, {about: this.server.hostName});
    }
}

/** Variables name a SOCKS5 proxy for everything and an HTTP proxy for FTP, the sessions take them. */
class ProxiesOfTheEnvironment extends BehindProxies {
    sshServer!: SshServer;
    ftpServer!: FtpServer;
    allProxy!: RelayedProxy;
    ftpProxy!: RelayedProxy;

    protected override async startServers(): Promise<void> {
        [this.sshServer, this.ftpServer, this.allProxy, this.ftpProxy] = await Promise.all([
            this.startSshServer({network: this.network}),
            this.startFtpServer({kind: "vsftpd", network: this.network}),
            this.startRelayedProxy("socks5"),
            this.startRelayedProxy("http"),
        ]);
    }

    protected override configure(configuration: Configuration, home: Home): void {
        const sessions = {
            [sshSessionName]: byHostName(sshSession(home, this.sshServer), this.sshServer),
            [ftpSessionName]: byHostName(ftpSession(this.ftpServer), this.ftpServer),
        };
        for (const [name, session] of Object.entries(sessions))
            configuration.sessions[name] = withProxyOfTheEnvironment(session);
    }

    protected override async trustServers(): Promise<void> {
        await trustHostKeys(this.home, this.sshServer, {host: this.sshServer.hostName, port: this.sshServer.port});
    }

    protected override environment(): Record<string, string> {
        return {ALL_PROXY: proxyUrlOf(this.allProxy), ftp_proxy: proxyUrlOf(this.ftpProxy)};
    }
}

/** ALL_PROXY names a proxy that does not reach the server, the host does: a session gets there only past the proxy. */
class ServerPastTheProxy extends BehindProxies {
    server!: SshServer;
    proxy!: RelayedProxy;

    protected override async startServers(): Promise<void> {
        [this.server, this.proxy] = await Promise.all([this.startSshServer(), this.startRelayedProxy("socks5")]);
    }

    protected override configure(configuration: Configuration, home: Home): void {
        const session = sshSession(home, this.server);
        configuration.sessions[defaultModeSessionName] = session;
        configuration.sessions[environmentSessionName] = withProxyOfTheEnvironment(session);
    }

    protected override trustServers(): Promise<void> {
        return trustHostKeys(this.home, this.server);
    }

    protected override environment(): Record<string, string> {
        return {ALL_PROXY: proxyUrlOf(this.proxy)};
    }
}

class ServerInNoProxy extends ServerPastTheProxy {
    protected override environment(): Record<string, string> {
        return {...super.environment(), NO_PROXY: this.server.host};
    }
}

new Suite("Connecting through a proxy").define((suite) => {
    suite.test(SshBehindSocks5, "SSH through SOCKS5 asks for the proxy's password once per start, not for a reconnect", async (fixture) => {
        const {relay} = fixture.proxy;
        const {session} = await fixture.connectCompletely();
        await session.terminals();
        assert.equal(fixture.proxyPromptCount, 1);
        const connections = relay.connectionCount;
        assert.ok(connections > 0, "nothing went through the proxy");

        await fixture.reconnected(session);

        assert.ok(relay.connectionCount > connections, "the reconnect did not go through the proxy");
        assert.equal(fixture.proxyPromptCount, 1);

        await fixture.application.restart();
        await fixture.connectCompletely();
        assert.equal(fixture.proxyPromptCount, 1);
    });

    suite.test(FtpBehindHttpConnect, "FTP through HTTP CONNECT downloads and uploads", async (fixture) => {
        const {application, home, server} = fixture;
        const download = Buffer.alloc(transferSize, "download");
        const upload = Buffer.alloc(transferSize, "upload");
        await server.writeFile(`${server.homeDirectory}/download.bin`, download);
        fs.writeFileSync(path.join(home.directory, "upload.bin"), upload);
        const {fileGrid} = await fixture.connectCompletely();

        await fileGrid.openRemoteMenu("download.bin");
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");
        const localFile = path.join(home.directory, "download.bin");
        await waitForContent("the download", () => fs.promises.readFile(localFile), download);

        await fileGrid.openLocalMenu("upload.bin");
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");
        await waitForContent("the upload", () => server.readFile(`${server.homeDirectory}/upload.bin`), upload);

        assert.equal(fixture.proxyPromptCount, 1);
    });

    const protocols: Array<[string, FixtureClass<Suite, BehindOneProxy>]> = [
        ["SSH", SshBehindSocks5],
        ["FTP", FtpBehindHttpConnect],
    ];
    for (const [protocol, fixtureClass] of protocols) {
        suite.test(fixtureClass, `${protocol}: a wrong proxy password fails with the reason and is asked for again`, async (fixture) => {
            const failure = await fixture.failureOf(await fixture.beginConnect(wrongPassword));
            assert.ok(failure.includes(refusedLogin), failure);

            await fixture.connectCompletely();

            assert.equal(fixture.proxyPromptCount, 2);
        });
    }

    suite.test(ProxiesOfTheEnvironment, "SSH takes the proxy of ALL_PROXY, FTP the one of ftp_proxy", async (fixture) => {
        const {allProxy, application, ftpProxy, ftpServer} = fixture;
        await fixture.connect(sshSessionName);
        assert.ok(allProxy.relay.connectionCount > 0, "SSH did not go through the proxy of ALL_PROXY");
        assert.equal(ftpProxy.relay.connectionCount, 0);
        const connections = allProxy.relay.connectionCount;

        await application.sessionConfigurations.select(ftpSessionName);
        const session = await application.sessions.beginConnect();
        await answerPasswordPrompt(application, ftpServer.password);
        const fileGrid = await session.fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();

        assert.ok(ftpProxy.relay.connectionCount > 0, "FTP did not go through the proxy of ftp_proxy");
        assert.equal(allProxy.relay.connectionCount, connections);
        assert.equal(fixture.proxyPromptCount, 0);
    });

    suite.test(ServerPastTheProxy, "a session with the default mode ignores ALL_PROXY, one from the environment does not", async (fixture) => {
        const {application, proxy} = fixture;
        await fixture.connect(defaultModeSessionName);
        assert.equal(proxy.relay.connectionCount, 0);

        await application.sessionConfigurations.select(environmentSessionName);
        // Held until the session is seen, it could have failed before.
        proxy.relay.hold();
        const failing = await application.sessions.beginConnect();
        await proxy.relay.waitForConnections(1);
        proxy.relay.release();
        await fixture.failureOf(failing);
        assert.equal(proxy.relay.connectionCount, 1);
    });

    suite.test(ServerInNoProxy, "a session on a host in NO_PROXY connects past the proxy of ALL_PROXY", async (fixture) => {
        await fixture.connect(environmentSessionName);
        assert.equal(fixture.proxy.relay.connectionCount, 0);
    });
});
