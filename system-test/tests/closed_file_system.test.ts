// Sessions that do not open their SFTP channel by themselves: the file explorer offers to open it.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Relay, Session, SshServer} from "../framework/index.ts";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondRemote = 2;

const sessionName = "test server";
const localFile = "local.txt";
const remoteFile = "remote.txt";

/** A session on an SSH server behind a relay, with the SFTP channel by default turned off. */
class ConnectedWithoutFileSystem extends Fixture {
    protected readonly opensByDefault: boolean = false;
    application!: Application;
    fileGrid!: FileGrid;
    relay!: Relay;
    server!: SshServer;
    session!: Session;

    protected async beforeConnect(): Promise<void> {}

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        await this.server.writeFile(`${this.server.homeDirectory}/${remoteFile}`, "remote\n");
        await this.beforeConnect();
        this.relay = await this.startRelay(this.server);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            const session = sshSession(home, this.server, this.relay);
            configuration.sessions[sessionName] = {...session, engine: {...session.engine, openSftpByDefault: this.opensByDefault}};
        });
        fs.writeFileSync(path.join(home.directory, localFile), "local\n");
        await trustHostKeys(home, this.server, this.relay);
        this.application = await this.startApplication({home});
        this.session = await this.application.connect();
        await this.look();
    }

    /** Finds the file explorer of the session, which is another one after a loss and after a reconnect. */
    async look(): Promise<void> {
        const fileGrid = await this.session.fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
    }

    async loseConnectionAndReconnect(): Promise<void> {
        this.relay.hold();
        this.relay.drop();
        await this.session.waitForConnectionLoss();
        this.relay.release();
        await this.session.reconnect();
        await this.session.waitUntilReconnected();
        await this.look();
    }
}

/** The same with a server that has no SFTP for now. */
class ConnectedWithoutSftp extends ConnectedWithoutFileSystem {
    protected override async beforeConnect(): Promise<void> {
        await this.server.makeFileTransferSwitchable();
        await this.server.switchFileTransfer(false);
    }
}

/** The same with a session that tries to open the channel by itself. */
class ConnectedByDefaultWithoutSftp extends ConnectedWithoutSftp {
    protected override readonly opensByDefault = true;
}

new Suite("Closed file system").define((suite) => {
    suite.test(ConnectedWithoutFileSystem, "the local side lists its files without the channel", async ({fileGrid}) => {
        await fileGrid.localItem(localFile).waitForCount(1);
        await fileGrid.openChannelButton(remote).waitForCount(1);
        await fileGrid.openChannelButton(local).waitForCount(0);
    });

    suite.test(ConnectedWithoutFileSystem, "the button of the remote side opens the channel", async ({fileGrid}) => {
        await fileGrid.openChannelButton(remote).click();

        await fileGrid.waitForRemoteListing();
        await fileGrid.remoteItem(remoteFile).waitForCount(1);
        await fileGrid.openChannelButton(remote).waitForCount(0);
    });

    suite.test(ConnectedWithoutFileSystem, "one button opens the channel for both remote sides", async ({fileGrid}) => {
        await fileGrid.showOrigin(0, "remote");
        await fileGrid.openChannelButton(secondRemote).click();

        await fileGrid.item(remote, remoteFile).waitForCount(1);
        await fileGrid.item(secondRemote, remoteFile).waitForCount(1);
        await fileGrid.openChannelButton(remote).waitForCount(0);
        await fileGrid.openChannelButton(secondRemote).waitForCount(0);
    });

    suite.test(ConnectedWithoutFileSystem, "a reconnect offers the channel again when it was not open", async (fixture) => {
        await fixture.fileGrid.openChannelButton(remote).waitForCount(1);

        await fixture.loseConnectionAndReconnect();

        await fixture.fileGrid.openChannelButton(remote).click();
        await fixture.fileGrid.remoteItem(remoteFile).waitForCount(1);
    });

    suite.test(ConnectedWithoutFileSystem, "a reconnect opens the channel again that the user opened", async (fixture) => {
        await fixture.fileGrid.openChannelButton(remote).click();
        await fixture.fileGrid.remoteItem(remoteFile).waitForCount(1);

        await fixture.loseConnectionAndReconnect();

        await fixture.fileGrid.waitForRemoteListing();
        await fixture.fileGrid.remoteItem(remoteFile).waitForCount(1);
        await fixture.fileGrid.openChannelButton(remote).waitForCount(0);
    });

    suite.test(ConnectedWithoutSftp, "a server that refuses the channel leaves the button to try again", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        await fileGrid.openChannelButton(remote).click();
        await fileGrid.openChannelFailure(remote).waitForCount(1);
        assert.equal(await confirmDialog(application).question(), null);

        await server.switchFileTransfer(true);
        await fileGrid.openChannelButton(remote).click();

        await fileGrid.remoteItem(remoteFile).waitForCount(1);
        await fileGrid.openChannelButton(remote).waitForCount(0);
    });

    suite.test(ConnectedByDefaultWithoutSftp, "a channel that did not open by default can be tried again", async (fixture) => {
        const {fileGrid, server} = fixture;
        await fileGrid.openChannelFailure(remote).waitForCount(1);

        await server.switchFileTransfer(true);
        await fileGrid.openChannelButton(remote).click();

        await fileGrid.remoteItem(remoteFile).waitForCount(1);
        await fileGrid.openChannelButton(remote).waitForCount(0);
    });
});
