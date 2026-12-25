import assert from "node:assert/strict";
import {assertSameItems, Fixture, shellSession, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, Relay, Session, SshServer, WaitOptions} from "../framework/index.ts";

const serverSession = "silent server";
const shell = "laptop";
/** A page that shows output without end answers late. */
const busyPageOptions = {timeoutMilliseconds: 15_000};
/** Each refusal that unwound through the WebAssembly code left a bit of its stack behind, and threw in the page. */
const refusedWritesToWaitFor = 200;
const refusalWaitOptions = {timeoutMilliseconds: 30_000};
/** Makes the terminals the page creates from now on refuse output like xterm does once more waits than it keeps. */
const refuseTerminalOutput = `(() => {
    globalThis.__refusedWrites = 0;
    const set = globalThis.terminalUtility.set;
    globalThis.terminalUtility.set = (id, terminal, addons) => {
        terminal.write = () => {
            ++globalThis.__refusedWrites;
            throw new Error("write data discarded, use flow control to avoid losing data");
        };
        set(id, terminal, addons);
    };
})()`;
/** What the backend logs when a connect to an SSH server fails. */
const connectFailureLine = "Failed to connect to SSH server";
const creationFailureHeader = "Session Creation Failed";
/** Whether a dialog is open that tells why a session could not be opened, as an expression for the page. */
const creationFailureShown = `[...document.querySelectorAll("dialog[open]")].some((dialog) =>
    dialog.textContent.includes(${JSON.stringify(creationFailureHeader)}))`;

/**
 * One application with a session on an SSH server that does not answer: the session connects to a relay in front of
 * the server, which holds everything back. The settings also have a local shell.
 */
class ApplicationWithSilentServer extends Fixture {
    server!: SshServer;
    relay!: Relay;
    application!: Application;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        this.relay = await this.startRelay(this.server);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[serverSession] = sshSession(home, this.server, this.relay);
            configuration.sessions[shell] = shellSession();
        });
        await trustHostKeys(home, this.server, this.relay);
        this.relay.hold();
        this.application = await this.startApplication({home});
        await this.application.sessionConfigurations.select(serverSession);
    }

    /** A session that is still opening: its connect reached the relay and waits there for the server. */
    async beginConnect(): Promise<Session> {
        const session = await this.application.sessions.beginConnect();
        await this.relay.waitForConnections(1);
        return session;
    }

    /** Ends the session while its connect still waits for the server. */
    async endWhileConnecting(session: Session): Promise<void> {
        await session.end();
        // Not ended by a connect that ran into its timeout meanwhile: the backend still holds its connection.
        assert.equal(this.relay.openConnectionCount, 1);
    }

    /** The frontend still does its work: it opens a local shell and lists it as the only session. */
    async assertApplicationWorks(): Promise<void> {
        await this.application.sessionConfigurations.select(shell);
        const laptop = await this.application.connect();
        assert.deepEqual((await this.application.sessions.list()).map((session) => session.id), [laptop.id]);
    }
}

/**
 * One application with a session on an SSH server behind a relay that lets everything through, and a local shell.
 * A test takes the server away by dropping and holding the relay.
 */
class ApplicationWithServerBehindRelay extends Fixture {
    server!: SshServer;
    relay!: Relay;
    application!: Application;
    /** What the login shells of the server run first, nothing unless a fixture that derives from this one says so. */
    protected readonly loginScript: string | undefined = undefined;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer({loginScript: this.loginScript});
        this.relay = await this.startRelay(this.server);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[serverSession] = sshSession(home, this.server, this.relay);
            configuration.sessions[shell] = shellSession();
        });
        await trustHostKeys(home, this.server, this.relay);
        this.application = await this.startApplication({home});
        await this.application.sessionConfigurations.select(serverSession);
    }

    /**
     * An open session that has all it asks the server for while it opens: its terminal has its channel and its file
     * explorer the first listing. A server that goes away after that fails no request of the session's own.
     */
    async connectCompletely(options: WaitOptions = {}): Promise<Session> {
        const session = await this.application.connect();
        await session.terminals(options);
        const fileGrid = await session.fileGrid();
        assert.ok(fileGrid, "the session has a file explorer");
        await fileGrid.waitForRemoteListing(options);
        return session;
    }

    /** Takes the server away from the session and resolves once the session noticed. */
    async loseServer(session: Session, options: WaitOptions = {}): Promise<void> {
        this.relay.hold();
        this.relay.drop();
        await session.waitForConnectionLoss(options);
    }

    /** An open session that lost its server and reconnects: the connect of the reconnect waits at the relay. */
    async beginReconnect(): Promise<Session> {
        const session = await this.connectCompletely();
        const connections = this.relay.connectionCount;
        await this.loseServer(session);
        await session.reconnect();
        await this.relay.waitForConnections(connections + 1);
        return session;
    }
}

/** The same, but the terminal of a session never falls silent: its shell prints without end. */
class ApplicationWithPrintingServer extends ApplicationWithServerBehindRelay {
    protected override readonly loginScript = "yes printing";
}

/** The same, but the shell of a session prints about 2 MB once it started, then falls silent. */
class ApplicationWithOutputBurst extends ApplicationWithServerBehindRelay {
    protected override readonly loginScript = "seq 1 300000";
}

new Suite("Connecting session").define((suite) => {
    suite.test(ApplicationWithSilentServer, "a session that still connects is ended at once", async (fixture) => {
        const session = await fixture.beginConnect();
        assert.equal(await session.state(), "opening");

        await fixture.endWhileConnecting(session);

        assert.deepEqual(await fixture.application.sessions.list(), []);
    });

    suite.test(ApplicationWithSilentServer, "a connect that fails after its session was ended does no harm", async (fixture) => {
        const {application, relay} = fixture;
        const session = await fixture.beginConnect();
        await session.end();

        relay.drop();
        await application.waitForOutput(connectFailureLine);

        await fixture.assertApplicationWorks();
        // Nobody asked for that session any more, so no dialog tells that it failed.
        assert.equal(await application.page.evaluate(creationFailureShown), false);
    });

    suite.test(ApplicationWithSilentServer, "a connect that comes through after its session was ended is disconnected again", async (fixture) => {
        const {application, relay} = fixture;
        await fixture.endWhileConnecting(await fixture.beginConnect());

        relay.release();
        // The backend logged in and nothing owns that session: it must not stay connected to the server.
        await relay.waitForNoOpenConnection();

        await fixture.assertApplicationWorks();
    });

    suite.test(ApplicationWithSilentServer, "a session whose connect fails is removed and tells why", async (fixture) => {
        const {application, relay} = fixture;
        const session = await fixture.beginConnect();

        relay.drop();

        await session.element.waitForCount(0);
        await application.page.waitFor(creationFailureShown, "the dialog about the session that failed to open");
    });

    suite.test(ApplicationWithPrintingServer, "output on its way when the server goes away does no harm", async (fixture) => {
        const {application} = fixture;
        const session = await fixture.connectCompletely(busyPageOptions);

        await fixture.loseServer(session, busyPageOptions);

        assert.deepEqual((await application.sessions.list()).map((open) => open.id), [session.id]);
    });

    suite.test(ApplicationWithOutputBurst, "output the terminal refuses does no harm", async (fixture) => {
        const {application} = fixture;
        await application.page.evaluate(refuseTerminalOutput);
        const session = await fixture.connectCompletely(busyPageOptions);

        await application.page.waitFor(
            `globalThis.__refusedWrites >= ${refusedWritesToWaitFor}`,
            `${refusedWritesToWaitFor} refused writes`,
            refusalWaitOptions,
        );

        assert.deepEqual((await application.sessions.list()).map((open) => open.id), [session.id]);
        assert.match(application.output(), /dropped output it could not keep up with/);
    });

    suite.test(ApplicationWithServerBehindRelay, "the failing connect of an ended reconnect does no harm", async (fixture) => {
        const {application, relay} = fixture;
        const session = await fixture.beginReconnect();

        await session.end();
        relay.drop();
        await application.waitForOutput(connectFailureLine);

        await application.sessionConfigurations.select(shell);
        const laptop = await application.connect();
        assert.deepEqual((await application.sessions.list()).map((open) => open.id), [laptop.id]);
    });

    suite.test(ApplicationWithServerBehindRelay, "the failing connect of a cancelled reconnect does no harm", async (fixture) => {
        const {application, relay} = fixture;
        const session = await fixture.beginReconnect();

        await session.cancelReconnect();
        relay.drop();
        await application.waitForOutput(connectFailureLine);

        assert.equal(await session.isConnectionLost(), true);
        await application.sessionConfigurations.select(shell);
        const laptop = await application.connect();
        assertSameItems((await application.sessions.list()).map((open) => open.id), [session.id, laptop.id]);
    });
});
