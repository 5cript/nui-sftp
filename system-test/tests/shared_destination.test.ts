import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Home, OperationQueue, PageElement, SshServer} from "../framework/index.ts";

/** The place of the local side in the page. */
const local = 0;

const sessionName = "test server";
const targetName = "target.bin";
const firstDirectory = "first folder";
const secondDirectory = "second folder";
const smallName = "small.txt";
/** Takes about four seconds at the upload limit, room to queue the others. */
const uploadSize = 768 * 1024;
/** Longer than a session needs to connect and to remove an ended operation. */
const longUploadSize = 3 * 1024 * 1024;
const uploadLimitKibibytesPerSecond = 192;
const transferWaitMilliseconds = 40_000;
const cardSelector = ".opq-card";
const completedCardSelector = ".opq-card.opq-completed";
const waitingCardSelector = ".opq-card.opq-waiting";
const failedCardSelector = ".opq-card.opq-failed";
const partialSuccessCardSelector = ".opq-card.opq-partial-success";
const countSelector = ".opq-status-count";
const noteSelector = ".opq-note";
const fileRowSelector = ".opq-bulk-file-row";
const cancelButtonSelector = ".opq-cancel-main";
const moreCancelButtonSelector = ".opq-cancel-more";
const canceledCardSelector = ".opq-card.opq-canceled";
const discardButtonSelector = ".opq-discard-btn";
const removeButtonSelector = ".opq-dismiss-btn";
const continueButtonSelector = ".opq-actions .script-nui-button";
const menuItemSelector = ".script-nui-popup-menu__item";
const keepingPartialFiles = "Cancel and keep partial files";

/** An application connected to a server, with two files of one name in different local directories. */
class ConnectedWithTwoFilesOfOneName extends Fixture {
    server!: SshServer;
    home!: Home;
    application!: Application;
    fileGrid!: FileGrid;
    queue!: OperationQueue;

    /** The queue options of the session besides the limit. */
    protected queueOptions(): Record<string, unknown> {
        return {autoRemoveCompletedOperations: false};
    }

    protected get uploadSize(): number {
        return uploadSize;
    }

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {
                ...sshSession(home, this.server),
                queueOptions: {startInPausedState: false, transferLimitEnabled: true, uploadLimitKibibytesPerSecond, ...this.queueOptions()},
            };
        });
        for (const directory of [firstDirectory, secondDirectory]) {
            fs.mkdirSync(path.join(this.home.directory, directory));
            fs.writeFileSync(this.localPathOf(directory), this.contentOf(directory));
        }
        fs.writeFileSync(path.join(this.home.directory, secondDirectory, smallName), "small\n");
        await trustHostKeys(this.home, this.server);
        this.application = await this.startApplication({home: this.home});
        await this.connect();
    }

    /** Opens a session, the panels are its own from then on. */
    async connect(): Promise<void> {
        const session = await this.application.connect();
        const fileGrid = await session.fileGrid();
        const queue = await session.operationQueue();
        assert.ok(fileGrid !== null && queue !== null);
        this.fileGrid = fileGrid;
        this.queue = queue;
        await this.fileGrid.waitForRemoteListing();
    }

    localPathOf(directory: string): string {
        return path.join(this.home.directory, directory, targetName);
    }

    contentOf(directory: string): Buffer {
        return Buffer.alloc(this.uploadSize, directory);
    }

    /** Uploads the file of the directory the local side shows. */
    async upload(name: string): Promise<void> {
        await this.fileGrid.openLocalMenu(name);
        await this.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(this.application).press("yes");
    }

    /** Deletes the local directory the first upload reads from. The local side shows the home then. */
    async deleteFirstDirectory(): Promise<void> {
        await this.fileGrid.item(local, "..").doubleClick();
        await this.fileGrid.openLocalMenu(firstDirectory);
        await this.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(this.application).press("yes");
        await this.waitForCards(waitingCardSelector, 1);
    }

    async pressInQueue(text: string): Promise<void> {
        await this.queue.element.element("button", text).click();
    }

    async uploadFirst(): Promise<void> {
        await this.fileGrid.item(local, firstDirectory).doubleClick();
        await this.upload(targetName);
        await this.waitForCards(cardSelector, 1);
    }

    /** Uploads the other file of that name, which waits then. The local side shows the home before. */
    async uploadSecond(): Promise<void> {
        await this.fileGrid.item(local, secondDirectory).doubleClick();
        await this.fileGrid.item(local, smallName).waitForCount(1);
        await this.upload(targetName);
        await this.waitForCards(waitingCardSelector, 1);
    }

    async uploadBoth(): Promise<void> {
        await this.uploadFirst();
        await this.fileGrid.item(local, "..").doubleClick();
        await this.uploadSecond();
    }

    /** Uploads both files of the second directory as one operation. The local side shows the home before. */
    async uploadSecondDirectoryFiles(): Promise<void> {
        const {page} = this.application;
        await this.fileGrid.item(local, secondDirectory).doubleClick();
        await this.fileGrid.item(local, smallName).click();
        const {x, y} = await this.fileGrid.item(local, targetName).actionPoint("click", {});
        await page.clickAt(x, y, "left", ["Shift"]);
        await this.fileGrid.item(local, targetName).rightClick();
        await this.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(this.application).press("yes");
    }

    cards(selector: string): PageElement {
        return this.queue.element.element(selector);
    }

    waitForCards(selector: string, count: number): Promise<void> {
        return this.cards(selector).waitForCount(count, {timeoutMilliseconds: transferWaitMilliseconds});
    }

    /** How many files in flight the card that waits shows. */
    shownFileRows(): Promise<number> {
        return this.application.page.evaluate<number>(
            `[...document.querySelectorAll("${waitingCardSelector} ${fileRowSelector}")].filter((row) => row.offsetParent !== null).length`,
        );
    }

    uploaded(): Promise<Buffer> {
        return this.server.readFile(`${this.server.homeDirectory}/${targetName}`);
    }
}

/** The same, ended operations leave the queue by themselves. */
class ConnectedWithEndedOperationsRemoved extends ConnectedWithTwoFilesOfOneName {
    protected override queueOptions(): Record<string, unknown> {
        return {autoRemoveCompletedOperations: true};
    }

    protected override get uploadSize(): number {
        return longUploadSize;
    }
}

new Suite("Transfers to the same file").define((suite) => {
    suite.test(ConnectedWithTwoFilesOfOneName, "the second one says what it waits for and goes on by itself", async (fixture) => {
        await fixture.uploadBoth();
        const [note] = await fixture.cards(waitingCardSelector).element(noteSelector).texts();
        assert.ok(note!.includes(fixture.localPathOf(firstDirectory)), note);

        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(secondDirectory)));
        assert.equal((await confirmDialog(fixture.application).question()), null);
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a local folder is deleted once the upload from it is done, and says so meanwhile", async (fixture) => {
        const source = fixture.localPathOf(firstDirectory);
        await fixture.uploadFirst();
        await fixture.deleteFirstDirectory();
        const [note] = await fixture.cards(waitingCardSelector).element(noteSelector).texts();
        assert.ok(note!.includes(source), note);
        assert.ok(fs.existsSync(source));

        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(firstDirectory)));
        assert.ok(!fs.existsSync(path.dirname(source)));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a single local file is deleted once its upload is done", async (fixture) => {
        const source = fixture.localPathOf(firstDirectory);
        await fixture.uploadFirst();
        await fixture.fileGrid.openLocalMenu(targetName);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(waitingCardSelector, 1);
        assert.ok(fs.existsSync(source));

        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(firstDirectory)));
        assert.ok(!fs.existsSync(source));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a local folder is not deleted after a failed upload from it unless asked for anew", async (fixture) => {
        const source = fixture.localPathOf(firstDirectory);
        await fixture.uploadFirst();
        await fixture.deleteFirstDirectory();
        // Nobody allowed the upload to replace it.
        await fixture.server.writeFile(`${fixture.server.homeDirectory}/${targetName}`, "from somebody else\n");

        await fixture.waitForCards(failedCardSelector, 1);
        const waiting = fixture.cards(waitingCardSelector);
        await fixture.application.page.waitFor(
            `document.querySelector("${waitingCardSelector} ${noteSelector}")?.textContent.includes("failed")`,
            "the delete says that the upload failed",
        );
        const [note] = await waiting.element(noteSelector).texts();
        assert.ok(note!.includes(source), note);

        await waiting.element(cancelButtonSelector).click();
        await fixture.waitForCards(waitingCardSelector, 0);
        assert.ok(fs.existsSync(source));
        await fixture.fileGrid.openLocalMenu(firstDirectory);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(completedCardSelector, 1);
        assert.ok(!fs.existsSync(path.dirname(source)));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a Cancel All also cancels the delete that waits for the upload", async (fixture) => {
        const source = fixture.localPathOf(firstDirectory);
        await fixture.uploadFirst();
        await fixture.deleteFirstDirectory();
        await fixture.pressInQueue("Cancel All");
        await fixture.waitForCards(canceledCardSelector, 2);
        await fixture.waitForCards(completedCardSelector, 0);
        assert.ok(fs.existsSync(source));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a local folder is deleted only after the upload from it that was queued while paused", async (fixture) => {
        const source = fixture.localPathOf(firstDirectory);
        await fixture.pressInQueue("Pause");
        await fixture.uploadFirst();
        await fixture.deleteFirstDirectory();
        await fixture.pressInQueue("Continue");
        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(firstDirectory)));
        assert.ok(!fs.existsSync(path.dirname(source)));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "a delete on the server says while paused that it waits for a download", async (fixture) => {
        await fixture.uploadFirst();
        await fixture.waitForCards(completedCardSelector, 1);
        await fixture.fileGrid.item(local, "..").doubleClick();
        await fixture.fileGrid.item(local, firstDirectory).waitForCount(1);
        await fixture.pressInQueue("Pause");
        await fixture.fileGrid.openRemoteMenu(targetName);
        await fixture.fileGrid.chooseMenuEntry("Download");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(cardSelector, 2);
        await fixture.fileGrid.openRemoteMenu(targetName);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(waitingCardSelector, 1);
        const [note] = await fixture.cards(waitingCardSelector).element(noteSelector).texts();
        assert.ok(note!.includes(`${fixture.server.homeDirectory}/${targetName}`), note);

        await fixture.pressInQueue("Continue");
        await fixture.waitForCards(completedCardSelector, 3);
        const downloaded = fs.readFileSync(path.join(fixture.home.directory, targetName));
        assert.ok(downloaded.equals(fixture.contentOf(firstDirectory)));
        await assert.rejects(fixture.uploaded());
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "canceling the one that waits leaves the other one alone", async (fixture) => {
        await fixture.uploadBoth();
        await fixture.cards(waitingCardSelector).element(cancelButtonSelector).click();
        await fixture.waitForCards(waitingCardSelector, 0);

        await fixture.waitForCards(completedCardSelector, 1);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(firstDirectory)));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "one canceled while it waits can go on but kept no partial files", async (fixture) => {
        await fixture.uploadBoth();
        await fixture.cards(waitingCardSelector).element(moreCancelButtonSelector).click();
        await fixture.application.page.element(menuItemSelector, keepingPartialFiles).click();
        await fixture.waitForCards(canceledCardSelector, 1);
        const canceled = fixture.cards(canceledCardSelector);
        await canceled.element(removeButtonSelector).waitForCount(1);
        assert.equal(await canceled.element(discardButtonSelector).count(), 0);
        const [note] = await canceled.element(noteSelector).texts();
        assert.ok(!note!.includes("partial files"), note);

        await canceled.element(continueButtonSelector).click();
        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(secondDirectory)));
    });

    suite.test(ConnectedWithTwoFilesOfOneName, "several files as one operation wait once only the taken one is left", async (fixture) => {
        await fixture.uploadFirst();
        await fixture.fileGrid.item(local, "..").doubleClick();
        await fixture.uploadSecondDirectoryFiles();
        await fixture.waitForCards(waitingCardSelector, 1);
        assert.equal((await fixture.server.readFile(`${fixture.server.homeDirectory}/${smallName}`)).toString(), "small\n");
        const [note] = await fixture.cards(waitingCardSelector).element(noteSelector).texts();
        assert.ok(note!.includes(fixture.localPathOf(firstDirectory)), note);
        assert.equal(await fixture.shownFileRows(), 1);

        await fixture.waitForCards(waitingCardSelector, 0);
        await fixture.waitForCards(completedCardSelector, 1);
        await fixture.waitForCards(partialSuccessCardSelector, 1);
        assert.deepEqual(await fixture.cards(partialSuccessCardSelector).element(countSelector).texts(), ["1/2"]);
        assert.ok((await fixture.uploaded()).equals(fixture.contentOf(firstDirectory)), "nobody allowed to replace it");
    });

    suite.test(ConnectedWithEndedOperationsRemoved, "one that waits for another session stays while ended ones behind it are removed", async (fixture) => {
        await fixture.uploadFirst();
        await fixture.connect();
        await fixture.uploadSecond();
        await fixture.upload(smallName);
        await fixture.waitForCards(cardSelector, 2);

        await fixture.waitForCards(cardSelector, 1);
        assert.equal(await fixture.cards(waitingCardSelector).count(), 1);
    });
});
