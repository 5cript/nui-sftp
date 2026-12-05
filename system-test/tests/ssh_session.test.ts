import assert from "node:assert/strict";
import fs from "node:fs";
import {Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, SshServer} from "../framework/index.ts";

const sessionName = "test server";
/** The dialog that asks about an unknown host key, and its button that trusts the key for good. */
const hostKeyPrompt = "dialog#HostKeyPrompter[open]";
const trustAlwaysButton = "#HostKeyPrompter_ok";

/** One application whose settings have a session on an SSH server of the test, with its host keys known. */
class ApplicationWithServer extends Fixture {
    server!: SshServer;
    application!: Application;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = sshSession(home, this.server);
        });
        await trustHostKeys(home, this.server);
        this.application = await this.startApplication({home});
    }
}

/** The same, but the home does not know the host keys of the server. */
class ApplicationWithUnknownServer extends Fixture {
    server!: SshServer;
    application!: Application;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = sshSession(home, this.server);
        });
        this.application = await this.startApplication({home});
    }
}

new Suite("SSH session").define((suite) => {
    suite.test(ApplicationWithServer, "connecting logs in on the server", async (fixture) => {
        const session = await fixture.application.connect();
        assert.equal(session.name, sessionName);
        await session.waitForTitle(`${fixture.server.user}@${fixture.server.host}:${fixture.server.port}`);
    });

    suite.test(ApplicationWithServer, "a session on a server has every panel", async (fixture) => {
        const session = await fixture.application.connect();
        assert.equal((await session.terminals()).length, 1);
        assert.notEqual(await session.fileGrid(), null);
        assert.notEqual(await session.operationQueue(), null);
        assert.notEqual(await session.fileTracking(), null);
        assert.notEqual(await session.commandHistory(), null);
        assert.notEqual(await session.commandSnippets(), null);
    });

    suite.test(ApplicationWithUnknownServer, "a trusted host key is saved in the SSH directory of the session", async (fixture) => {
        const {application, server} = fixture;
        const prompt = application.page.element(hostKeyPrompt);

        await Promise.all([application.connect(), prompt.element(trustAlwaysButton).click()]);

        const [hostKeyLine] = (await server.knownHostsLines()).split("\n").filter((line) => !line.startsWith("#"));
        assert.equal(fs.readFileSync(application.home.knownHostsFile, "utf8").trim(), hostKeyLine);
    });

    suite.test(ApplicationWithUnknownServer, "a host key trusted for good is not asked about again", async (fixture) => {
        const {application} = fixture;
        const prompt = application.page.element(hostKeyPrompt);
        const [session] = await Promise.all([application.connect(), prompt.element(trustAlwaysButton).click()]);
        await session.end();

        await application.connect();
        assert.equal(await prompt.exists(), false);
    });

    suite.test(ApplicationWithServer, "ending the session removes it", async (fixture) => {
        const session = await fixture.application.connect();
        await session.end();
        assert.deepEqual(await fixture.application.sessions.list(), []);
    });
});
