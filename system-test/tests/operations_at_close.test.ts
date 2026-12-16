import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, saveProgressDialog, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, ConfirmDialog, FileGrid, Home, SaveProgressDialog, Session, SshServer} from "../framework/index.ts";
import {sleep} from "../framework/utility.ts";

const sessionName = "test server";
/** Downloaded at the session's limit it takes about a minute, room for the steps of a test. */
const bigName = "big.bin";
const bigSize = 2 * 1024 * 1024;
/** A document whose save takes several seconds at the session's upload limit. */
const documentName = "large.txt";
const documentText = "x".repeat(127 * 1024) + "\n";
/** The close's question about operations: Abort All, Abort All and Keep Partial Files, Cancel. */
const abortAll = "yes";
const abortAllKeepingPartialFiles = "no";
const operationsQuestion = "Abort Running Operations?";
/** The unsaved confirm's Save. */
const saveAnswer = "yes";
const partialSuffix = ".filepart";
const partialWaitMilliseconds = 30_000;
const partialPollMilliseconds = 50;

/** An application connected to an SSH server whose transfers the session limits, the local side lists the home. */
class ConnectedWithLimits extends Fixture {
    server!: SshServer;
    home!: Home;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;

    /** The transfer options of the session, as the settings store them. */
    protected sftpOptions(): Record<string, unknown> {
        return {};
    }

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        await this.server.writeFile(this.remotePathOf(bigName), Buffer.alloc(bigSize, "b"));
        await this.server.writeFile(this.remotePathOf(documentName), documentText);
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            const session = sshSession(home, this.server);
            configuration.sessions[sessionName] = {
                ...session,
                engine: {...session.engine, sftpOptions: this.sftpOptions()},
                queueOptions: {
                    startInPausedState: false,
                    transferLimitEnabled: true,
                    downloadLimitKibibytesPerSecond: 32,
                    uploadLimitKibibytesPerSecond: 16,
                },
            };
        });
        await trustHostKeys(this.home, this.server);
        this.application = await this.startApplication({home: this.home});
        this.session = await this.application.connect();
        const fileGrid = await this.session.fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
        await this.fileGrid.waitForRemoteListing();
    }

    remotePathOf(name: string): string {
        return `${this.server.homeDirectory}/${name}`;
    }

    localPathOf(name: string): string {
        return path.join(this.home.directory, name);
    }

    /** What the session's tab says, the question names the session by it. */
    get sessionTitle(): string {
        return `${this.server.user}@${this.server.host}:${this.server.port}`;
    }

    get partial(): string {
        return this.localPathOf(`${bigName}${partialSuffix}`);
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    get saveProgress(): SaveProgressDialog {
        return saveProgressDialog(this.application);
    }

    /** Downloads the big file into the home and resolves once its partial file holds the first bytes. */
    async downloading(): Promise<void> {
        await this.fileGrid.openRemoteMenu(bigName);
        await this.fileGrid.chooseMenuEntry("Download");
        await this.dialog.press("yes");
        const deadline = Date.now() + partialWaitMilliseconds;
        while (partialSize(this.partial) === 0) {
            if (Date.now() > deadline)
                throw new Error(`${this.partial} got no bytes within ${partialWaitMilliseconds} ms`);
            await sleep(partialPollMilliseconds);
        }
    }

    /** Asks the window to close and waits for the question about the operations. */
    async requestCloseAndWaitForOperations(): Promise<void> {
        await this.application.requestClose();
        await this.waitForOperationsQuestion();
    }

    async waitForOperationsQuestion(): Promise<void> {
        await this.dialog.waitUntilOpen();
        assert.ok((await this.dialog.text()).includes(operationsQuestion));
    }
}

/**
 * Like ConnectedWithLimits, a download that fails keeps its partial file: the shutdown leaves it, only the abort's
 * cancel deletes it.
 */
class ConnectedKeepingPartialFiles extends ConnectedWithLimits {
    protected override sftpOptions(): Record<string, unknown> {
        return {downloadOptions: {doCleanup: false}};
    }
}

/** Waits until the file holds more than @p bytes. */
async function waitForGrowth(file: string, bytes: number): Promise<void> {
    const deadline = Date.now() + partialWaitMilliseconds;
    while (partialSize(file) <= bytes) {
        if (Date.now() > deadline)
            throw new Error(`${file} did not grow past ${bytes} bytes within ${partialWaitMilliseconds} ms`);
        await sleep(partialPollMilliseconds);
    }
}

/** The size of the file, 0 while there is none. */
function partialSize(file: string): number {
    return fs.existsSync(file) ? fs.statSync(file).size : 0;
}

new Suite("Operations at close").define((suite) => {
    suite.test(ConnectedWithLimits, "a download under way is named with its session, Cancel keeps the app and the next close asks again", async (fixture) => {
        await fixture.downloading();
        await fixture.requestCloseAndWaitForOperations();
        const text = await fixture.dialog.text();
        assert.ok(text.includes(`${fixture.sessionTitle}: 1 queued or running`), text);

        await fixture.dialog.press("cancel");
        await fixture.dialog.waitUntilClosed();
        await waitForGrowth(fixture.partial, partialSize(fixture.partial));
        await fixture.requestCloseAndWaitForOperations();
        assert.equal(fs.existsSync(fixture.localPathOf(bigName)), false);
    });

    suite.test(ConnectedKeepingPartialFiles, "Abort All ends the app, the download's partial file goes", async (fixture) => {
        await fixture.downloading();
        await fixture.requestCloseAndWaitForOperations();

        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(abortAll)), 0);
        assert.equal(fs.existsSync(fixture.partial), false);
        assert.equal(fs.existsSync(fixture.localPathOf(bigName)), false);
    });

    suite.test(ConnectedWithLimits, "Abort All and Keep Partial Files ends the app, the partial file stays", async (fixture) => {
        await fixture.downloading();
        await fixture.requestCloseAndWaitForOperations();

        assert.equal(
            await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(abortAllKeepingPartialFiles)),
            0,
        );
        assert.ok(partialSize(fixture.partial) > 0);
        assert.ok(partialSize(fixture.partial) < bigSize);
        assert.equal(fs.existsSync(fixture.localPathOf(bigName)), false);
    });

    suite.test(ConnectedWithLimits, "the documents are asked first, their saves are not counted and are waited for after Abort All", async (fixture) => {
        const document = await fixture.fileGrid.openRemoteInEditor(
            fixture.server.homeDirectory,
            documentName,
            `${fixture.server.user}@${fixture.server.host}:${fixture.remotePathOf(documentName)}`,
        );
        await document.waitUntilOpen();
        await document.typeAtEnd("# saved at close");
        await document.waitForDirty(true);
        await fixture.downloading();

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(`Save Changes to '${documentName}'?`));
        await fixture.dialog.press(saveAnswer);
        await fixture.waitForOperationsQuestion();
        const text = await fixture.dialog.text();
        assert.ok(text.includes(`${fixture.sessionTitle}: 1 queued or running`), text);

        await fixture.dialog.press(abortAll);
        await fixture.saveProgress.waitUntilOpen();
        // Still running: the abort deleted the partial file, not the shutdown.
        await fixture.saveProgress.waitUntilAbortDone();
        assert.equal(fs.existsSync(fixture.partial), false);
        assert.equal(await fixture.application.waitForExit(), 0);
        assert.equal((await fixture.server.readFile(fixture.remotePathOf(documentName))).toString("utf8"), `${documentText}# saved at close`);
        assert.equal(fs.existsSync(fixture.partial), false);
    });

    suite.test(ConnectedWithLimits, "a close request while the operations question is open draws the eye to it", async (fixture) => {
        await fixture.downloading();
        await fixture.requestCloseAndWaitForOperations();
        const question = await fixture.dialog.question();
        const before = await fixture.dialog.attention();

        await fixture.application.requestClose();
        await fixture.application.waitForOutput("The window asks to close (request 2)");
        await fixture.application.page.waitFor(
            `document.querySelector('dialog[open] [data-test-question]')?.getAttribute("data-test-attention") !== ${JSON.stringify(before)}`,
            "the question to draw the eye",
        );
        assert.equal(await fixture.dialog.question(), question);
        assert.ok((await fixture.dialog.text()).includes(operationsQuestion));
    });
});
