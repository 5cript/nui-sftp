import assert from "node:assert/strict";
import {Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Session, SshServer} from "../framework/index.ts";

const sessionName = "test server";

/** One application whose settings have a session on an SSH server of the test. */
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

async function fileGridOf(session: Session): Promise<FileGrid> {
    const fileGrid = await session.fileGrid();
    assert.notEqual(fileGrid, null);
    return fileGrid!;
}

new Suite("File explorer").define((suite) => {
    suite.test(ApplicationWithServer, "the local side starts in the left column", async (fixture) => {
        const fileGrid = await fileGridOf(await fixture.application.connect());

        assert.deepEqual(await fileGrid.originsByColumn(), ["local", "remote"]);
    });

    suite.test(ApplicationWithServer, "picking the remote origin on the left shows the remote side there", async (fixture) => {
        const fileGrid = await fileGridOf(await fixture.application.connect());

        await fileGrid.showOtherOrigin(0);

        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);
    });

    suite.test(ApplicationWithServer, "picking the local origin on the left again swaps back", async (fixture) => {
        const fileGrid = await fileGridOf(await fixture.application.connect());

        await fileGrid.showOtherOrigin(0);
        await fileGrid.showOtherOrigin(0);

        assert.deepEqual(await fileGrid.originsByColumn(), ["local", "remote"]);
    });

    suite.test(ApplicationWithServer, "the next session shows the columns as the last one left them", async (fixture) => {
        const first = await fixture.application.connect();
        await (await fileGridOf(first)).showOtherOrigin(1);
        await first.end();

        const next = await fileGridOf(await fixture.application.connect());

        assert.deepEqual(await next.originsByColumn(), ["remote", "local"]);
    });

    suite.test(ApplicationWithServer, "an open session follows a swap in another one", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();

        await (await fileGridOf(second)).showOtherOrigin(0);
        await first.select();

        assert.deepEqual(await (await fileGridOf(first)).originsByColumn(), ["remote", "local"]);
    });
});
