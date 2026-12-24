import assert from "node:assert/strict";
import {confirmDialog, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Session, SshServer} from "../framework/index.ts";

const sessionName = "test server";
const languageSetting = "setting-general-general-localization-language";
/** Where a side is named: in the path bar and on the card on top of Places. */
const originNames = [
    ".nui-file-grid-path-bar .nui-file-grid-origin-chip .nui-file-grid-origin-kind",
    ".nui-file-grid-origin-card .nui-file-grid-origin-kind",
];
const remoteOnLeftSetting = "setting-general-general-userInterface-fileGridRemoteOnLeft";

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
        // Only a local session offers one or two columns.
        assert.equal(await fileGrid.otherColumnButton(0).count(), 0);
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

    suite.test(ApplicationWithServer, "the origin menu lists the local side first in both columns", async (fixture) => {
        const fileGrid = await fileGridOf(await fixture.application.connect());

        assert.deepEqual(await fileGrid.originMenuLabels(0), ["Local", "Remote"]);
        assert.deepEqual(await fileGrid.originMenuLabels(1), ["Local", "Remote"]);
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

    suite.test(ApplicationWithServer, "an open session names its sides in a newly chosen language", async (fixture) => {
        const {application} = fixture;
        const fileGrid = await fileGridOf(await application.connect());
        const waitForSide = async (name: string) => {
            for (const originName of originNames)
                await fileGrid.element.element(originName, name).waitForCount(1);
        };
        await waitForSide("Local");
        await waitForSide("Remote");

        await application.settings.open();
        await application.settings.choose(languageSetting, "Deutsch");
        await waitForSide("Lokal");
        await application.settings.choose(languageSetting, "Français (AI translated)");
        await waitForSide("Distant");
        await application.settings.close();
        // A changed language asks for a restart.
        await confirmDialog(application).press("ok");
        assert.deepEqual(await fileGrid.originMenuLabels(0), ["Local", "Distant"]);
    });

    suite.test(ApplicationWithServer, "the setting moves the remote side of an open session to the left", async (fixture) => {
        const {settings, sessionConfigurations} = fixture.application;
        const fileGrid = await fileGridOf(await fixture.application.connect());

        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.toggle(remoteOnLeftSetting);
        // The toolbar loads the session configurations after the save, the file explorers follow the same change.
        await sessionConfigurations.waitForLoads(loads + 1);
        await settings.close();

        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);
    });
});
