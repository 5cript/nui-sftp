import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Relay, Session, SshServer} from "../framework/index.ts";

const sessionName = "test server";
const uploadName = "upload.bin";
/** Minutes at the upload limit of the session, the upload is still running when the test closes the session. */
const uploadSize = 16 * 1024 * 1024;
const uploadLimitKibibytesPerSecond = 64;
/** What the upload sends before the server stops answering, beyond what the session sent before it. */
const uploadedBeforeTheHold = 128 * 1024;
const uploadWaitMilliseconds = 30_000;
/** The Yes of the open confirm dialog: the dialog names its buttons by its own id and the button. */
const confirmYesSelector = 'dialog[open] [id$="_yes"]';
/** How long a call of the session waits for the server, a close that waited for the upload's would take that long. */
const serverTimeoutSeconds = 60;
const closeLimitMilliseconds = 5_000;
/** Within the time a test gets, so a close that waits ends in the assertion. */
const closeWaitMilliseconds = 30_000;

/** An application with an open session on an SSH server behind a relay, the home holds a file to upload. */
class ConnectedBehindRelay extends Fixture {
    server!: SshServer;
    relay!: Relay;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        this.relay = await this.startRelay(this.server);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            const session = sshSession(home, this.server, this.relay);
            configuration.sessions[sessionName] = {
                ...session,
                engine: {...session.engine, sshOptions: {...session.engine.sshOptions, connectTimeoutSeconds: serverTimeoutSeconds}},
                queueOptions: {startInPausedState: false, transferLimitEnabled: true, uploadLimitKibibytesPerSecond},
            };
        });
        fs.writeFileSync(path.join(home.directory, uploadName), Buffer.alloc(uploadSize, "u"));
        await trustHostKeys(home, this.server, this.relay);
        this.application = await this.startApplication({home});
        this.session = await this.application.connect();
        const fileGrid = await this.session.fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
        await this.fileGrid.waitForRemoteListing();
    }

    /** Starts the upload and holds the relay once it is under way: from then on the server answers nothing. */
    async uploadUntilTheServerStopsAnswering(): Promise<void> {
        const before = this.relay.bytesToTarget;
        await this.fileGrid.openLocalMenu(uploadName);
        await this.fileGrid.chooseMenuEntry("Upload");
        await this.application.page.element(confirmYesSelector).click();
        await this.relay.waitForBytesToTarget(before + uploadedBeforeTheHold, uploadWaitMilliseconds);
        this.relay.hold();
    }
}

new Suite("Session close").define((suite) => {
    suite.test(ConnectedBehindRelay, "a session whose upload waits for a server that stopped answering ends at once", async (fixture) => {
        await fixture.uploadUntilTheServerStopsAnswering();

        const start = Date.now();
        await fixture.session.end({timeoutMilliseconds: closeWaitMilliseconds}).catch(() => {});
        const took = Date.now() - start;
        assert.ok(took < closeLimitMilliseconds, `the session took ${took} ms to end`);
    });
});
