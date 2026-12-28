import assert from "node:assert/strict";
import {assertMentions, assertMentionsNone, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, Session, SshServer, TransferLimit} from "../framework/index.ts";

const sessionName = "test server";
/** The rates of ApplicationWithLimitedServer, each with the arrow of its direction. */
const rates = ["↓ 2 MB/s", "↑ 500 KB/s"];

/** One application whose settings have a session on an SSH server of the test, with the queue options of the fixture. */
class ApplicationWithServer extends Fixture {
    server!: SshServer;
    application!: Application;

    /** The queue options of the session, as the settings store them. */
    protected queueOptions(): Record<string, unknown> {
        return {};
    }

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {...sshSession(home, this.server), queueOptions: this.queueOptions()};
        });
        await trustHostKeys(home, this.server);
        this.application = await this.startApplication({home});
    }
}

/** The same, the server has a transfer rate limit that is switched on. */
class ApplicationWithLimitedServer extends ApplicationWithServer {
    protected override queueOptions(): Record<string, unknown> {
        return {transferLimitEnabled: true, downloadLimitKibibytesPerSecond: 2048, uploadLimitKibibytesPerSecond: 500};
    }
}

async function transferLimitOf(session: Session): Promise<TransferLimit> {
    const queue = await session.operationQueue();
    assert.notEqual(queue, null);
    return queue!.transferLimit;
}

new Suite("Transfer rate limit").define((suite) => {
    suite.test(ApplicationWithServer, "a server without a limit starts with the limit off", async (fixture) => {
        const limit = await transferLimitOf(await fixture.application.connect());

        assert.equal(await limit.isOn(), false);
    });

    suite.test(ApplicationWithLimitedServer, "a session starts with the limit of its server", async (fixture) => {
        const limit = await transferLimitOf(await fixture.application.connect());

        assert.equal(await limit.isOn(), true);
        assertMentions(await limit.text(), ...rates);
    });

    suite.test(ApplicationWithLimitedServer, "the switch of the popup turns the limit off and keeps its rates", async (fixture) => {
        const limit = await transferLimitOf(await fixture.application.connect());

        await limit.toggle();
        await limit.waitForOn(false);
        assertMentionsNone(await limit.text(), ...rates);

        // The popup is still open, its switch is clicked alone.
        await limit.switch().click();
        await limit.waitForOn(true);
        assertMentions(await limit.text(), ...rates);
    });

    suite.test(ApplicationWithServer, "a limit that was switched on is on in the next session to the server", async (fixture) => {
        const first = await fixture.application.connect();
        const limit = await transferLimitOf(first);
        await limit.toggle();
        await limit.waitForOn(true);
        await first.end();

        const next = await transferLimitOf(await fixture.application.connect());
        await next.waitForOn(true);
    });
});
