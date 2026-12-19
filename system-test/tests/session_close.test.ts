import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, ExitStatus, FileGrid, Relay, Session, SshServer} from "../framework/index.ts";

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
/** The window's close waits at most 5 s for the abort, then the process ends; far below serverTimeoutSeconds. */
const exitLimitMilliseconds = 20_000;
/** The close's question about operations: Abort All and Keep Partial Files. */
const abortAllKeepingPartialFiles = "no";
/** What the backend logs when the abort reached the upload's cancel. */
const uploadCanceled = /UploadOperation: Upload of '.*' canceled\./;
/** The cancel of an operation card that deletes the partial files, it asks first. */
const cancelDeletingPartialFilesSelector = ".opq-cancel-main";

/** How the application ended, or null when it still ran after the limit. */
async function exitWithin(application: Application, limitMilliseconds: number): Promise<{status: ExitStatus} | null> {
    let timer: NodeJS.Timeout | undefined;
    const limit = new Promise<null>((resolve) => {
        timer = setTimeout(() => resolve(null), limitMilliseconds);
    });
    try {
        return await Promise.race([application.waitForExit().then((status) => ({status})), limit]);
    } finally {
        clearTimeout(timer);
    }
}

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

/** Ends the session of @p fixture and checks that it is gone within closeLimitMilliseconds. */
async function assertEndsAtOnce(fixture: ConnectedBehindRelay): Promise<void> {
    const start = Date.now();
    // A close that waits fails on the time below, the end's own timeout only bounds the test.
    await fixture.session.end({timeoutMilliseconds: closeWaitMilliseconds}).catch(() => {});
    const took = Date.now() - start;
    assert.ok(took < closeLimitMilliseconds, `the session took ${took} ms to end`);
    const open = await fixture.application.sessions.list();
    assert.ok(!open.some((session) => session.id === fixture.session.id), "the session is still open");
}

new Suite("Session close").define((suite) => {
    suite.test(ConnectedBehindRelay, "a session whose upload waits for a server that stopped answering ends at once", async (fixture) => {
        await fixture.uploadUntilTheServerStopsAnswering();

        await assertEndsAtOnce(fixture);
    });

    suite.test(ConnectedBehindRelay, "a session whose upload's cancel waits for a server that stopped answering ends at once", async (fixture) => {
        await fixture.uploadUntilTheServerStopsAnswering();
        const queue = await fixture.session.operationQueue();
        assert.ok(queue !== null);
        await queue.element.element(cancelDeletingPartialFilesSelector).click();
        await fixture.application.page.element(confirmYesSelector).click();
        await fixture.application.waitForOutput(uploadCanceled);

        await assertEndsAtOnce(fixture);
    });

    suite.test(ConnectedBehindRelay, "the window's close that aborts an upload waiting for a silent server ends the process", async (fixture) => {
        await fixture.uploadUntilTheServerStopsAnswering();
        await fixture.application.requestClose();
        const dialog = confirmDialog(fixture.application);
        await dialog.waitUntilOpen();
        assert.ok((await dialog.text()).includes("Abort Running Operations?"));

        const start = Date.now();
        await dialog.pressWithoutWaiting(abortAllKeepingPartialFiles);
        const exited = await exitWithin(fixture.application, exitLimitMilliseconds);
        const took = Date.now() - start;
        assert.notEqual(exited, null, `the process was still running ${took} ms after Abort All`);
        assert.equal(exited!.status, 0);
        assert.match(fixture.application.output(), uploadCanceled, "the abort never reached the upload");
    });
});
