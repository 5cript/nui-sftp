import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {byAttribute, byTestId, confirmDialog, Fixture, shellSession, skipOnboarding, sshSession, Suite, TimeoutError, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, Home, OperationQueue, Relay, Session, SessionLayout, SshServer} from "../framework/index.ts";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondLocal = 2;

const sessionName = "test server";
const shellName = "workstation";
const layoutName = "everything";
const localFile = "local.txt";
const localText = "local\n";
const localDirectory = "local folder";
/** Only in the local directory, tells its listing from the one of the home. */
const nestedFile = "nested.txt";
const remoteDirectory = "remote folder";
const menuInPlaceSelector = ".script-nui-popup-menu:not(.script-nui-popup-menu--measuring)";
const syncTitleSelector = ".sync-dialog-title";
const syncTitle = "Synchronize: local folder / remote folder";
const uploadName = "upload.bin";
const downloadName = "download.bin";
/** Takes about ten seconds at the upload limit, the connection is lost meanwhile. */
const uploadSize = 2 * 1024 * 1024;
const uploadLimitKibibytesPerSecond = 192;
const downloadLimitKibibytesPerSecond = 192;
const partialFileSuffix = ".filepart";
/** What the server gets besides the content of a file that goes on after a reconnect: the login, the listings. */
const sentBesidesTheRest = 128 * 1024;
/** What the upload sends before the connection is lost, beyond what the session sent before it. */
const uploadedBeforeTheLoss = 256 * 1024;
const uploadWaitMilliseconds = 40_000;
const serverGreeting = "printed by the server";
const lostMessage = "Connection lost";
const copyToOtherSide = "Copy to Other Side";
const pausedAttribute = "data-paused";
/** The first button of the operation queue: Pause, or Continue while it is paused. */
const pauseButtonSelector = ".opq-controls button";
const interruptedCardSelector = ".opq-card.opq-interrupted";
const refusedCardSelector = ".opq-card.opq-refused";
const waitingCardSelector = ".opq-card.opq-waiting";
const completedCardSelector = ".opq-card.opq-completed";
const failedCardSelector = ".opq-card.opq-failed";
const continueRefusedSelector = `${refusedCardSelector} .opq-actions .script-nui-button`;
const continueInterruptedSelector = `${interruptedCardSelector} .opq-actions .script-nui-button`;
const canceledCardSelector = ".opq-card.opq-canceled";
const keptCardSelector = ".opq-card.opq-kept";
const noteSelector = ".opq-note";
const cancelButtonSelector = ".opq-card .opq-cancel-main";
const moreCancelButtonSelector = ".opq-card .opq-cancel-more";
const discardButtonSelector = ".opq-discard-btn";
const continueButtonSelector = ".opq-kept .opq-actions .script-nui-button";
const menuItemSelector = ".script-nui-popup-menu__item";
const interruptedForGood = "Interrupted, cannot go on";
/** Takes seconds to copy, a loss right after the start is in the middle of it. The file on the server has no content. */
const largeCopySize = "4G";
const manyFiles = 3000;
/** What the moves of some of these files send. */
const sentForSomeMoves = 100 * 1024;
const waitsForConnection = "Waits for the connection";
const waitsForOtherConnection = "Waits for the connection of another operation";
const deletedLater = "deleted on the next connection";
const notWhileLost = "Not available while the connection is lost.";
const dockTabSelector = ".lm-TabBar-tab";
const dockTabCloseSelector = ".lm-TabBar-tabCloseIcon";
/** The server has no file transfer while this file is in the home of the user. */
const noFileTransferFile = "no-file-transfer";
/** The options of the key that logs in: every command goes through this one, a terminal asks for none. */
const switchableFileTransfer = `command="if [ -e ${noFileTransferFile} ] && [ -n \\"$SSH_ORIGINAL_COMMAND\\" ]; then exit 1; fi; \${SSH_ORIGINAL_COMMAND:-sh -l}"`;
const addTabButtonSelector = ".lm-TabBar-addButton";
const pathInputSelector = ".nui-file-grid-path-bar input";
const suggestionSelector = ".nui-file-explorer-suggestions-item";
const dockTabLabelSelector = ".lm-TabBar-tabLabel";
const fileWaitMilliseconds = 10_000;
const filePollMilliseconds = 50;

/** Closes every session within one task of the page. */
const clickEveryTabClose = `document.querySelectorAll(${JSON.stringify(`${byTestId("session-tabs")} .script-nui-tab button`)})
    .forEach((button) => button.click())`;

/** A swap of the sessions takes about 0.1 s. */
const tolerablePauseMilliseconds = 1_000;
/** Measures the longest time between two frames of the page from now on, in milliseconds. */
const longestPause = `(() => {
    globalThis.__longestPause = 0;
    let last = performance.now();
    const look = (now) => {
        globalThis.__longestPause = Math.max(globalThis.__longestPause, now - last);
        last = now;
        requestAnimationFrame(look);
    };
    requestAnimationFrame(look);
})()`;

/** Where every tab bar of the shown session is, with the label of the tab in front. */
const arrangement = `[...document.querySelectorAll(".lm-TabBar")].filter((bar) => bar.offsetParent !== null).map((bar) => {
    const {x, y, width} = bar.getBoundingClientRect();
    const front = bar.querySelector(".lm-mod-current ${dockTabLabelSelector}")?.textContent ?? "";
    return [front, Math.round(x), Math.round(y), Math.round(width)].join(" ");
}).sort()`;

/** Content in which every place differs, so a gap, a repetition or a swap shows. */
function variedContent(size: number): Buffer {
    const content = Buffer.alloc(size);
    for (let offset = 0; offset + 4 <= size; offset += 4)
        content.writeUInt32LE(offset, offset);
    return content;
}

/** Every panel at once, with a local shell next to the terminal of the server. */
function layoutWithEverything(): SessionLayout {
    const area = (...widgets: string[]) => ({type: "tab-area", widgets, currentIndex: 0});
    return {
        main: {
            type: "split-area",
            orientation: "horizontal",
            sizes: [0.4, 0.6],
            children: [
                {
                    type: "split-area",
                    orientation: "vertical",
                    sizes: [0.5, 0.5],
                    children: [area("terminal"), area(`local-shell:${shellName}`)],
                },
                {
                    type: "split-area",
                    orientation: "vertical",
                    sizes: [0.6, 0.4],
                    children: [area("file-explorer"), area("operation-queue")],
                },
            ],
        },
    };
}

/** An application with a session on a server behind a relay, which shows a local shell too. */
class ConnectedBehindRelay extends Fixture {
    server!: SshServer;
    relay!: Relay;
    home!: Home;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;
    queue!: OperationQueue;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer({loginScript: `echo '${serverGreeting}'; exec sh`});
        await this.server.run(["mkdir", `${this.server.homeDirectory}/${remoteDirectory}`]);
        await this.server.writeFile(`${this.server.homeDirectory}/${downloadName}`, variedContent(uploadSize));
        this.relay = await this.startRelay(this.server);
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {
                ...sshSession(home, this.server, this.relay),
                queueOptions: {startInPausedState: false, transferLimitEnabled: true, uploadLimitKibibytesPerSecond, downloadLimitKibibytesPerSecond},
            };
            configuration.sessions[shellName] = shellSession();
            configuration.sessionLayouts.ssh[layoutName] = layoutWithEverything();
        });
        fs.writeFileSync(this.inHome(localFile), localText);
        fs.mkdirSync(this.inHome(localDirectory));
        fs.writeFileSync(this.inHome(localDirectory, nestedFile), "nested\n");
        fs.writeFileSync(this.inHome(uploadName), variedContent(uploadSize));
        await trustHostKeys(this.home, this.server, this.relay);
        this.application = await this.startApplication({home: this.home});
        await this.application.sessionConfigurations.select(sessionName);
        await this.application.layouts.select(layoutName);
        this.session = await this.application.connect();
        await this.session.terminals();
        await this.look();
        await this.fileGrid.waitForRemoteListing();
        await this.fileGrid.item(local, localFile).waitForCount(1);
    }

    /** Finds the panels of the session, which are others after a loss and after a reconnect. */
    private async look(): Promise<void> {
        const fileGrid = await this.session.fileGrid();
        const queue = await this.session.operationQueue();
        assert.ok(fileGrid !== null && queue !== null);
        this.fileGrid = fileGrid;
        this.queue = queue;
    }

    /** The server goes away, whether the application knows or not. */
    dropServer(): void {
        this.relay.hold();
        this.relay.drop();
    }

    async loseConnection(): Promise<void> {
        this.dropServer();
        await this.session.waitForConnectionLoss();
        await this.look();
    }

    async reconnect(): Promise<void> {
        this.relay.release();
        await this.session.reconnect();
        await this.session.waitUntilReconnected();
        await this.session.terminals();
        await this.look();
        await this.fileGrid.waitForRemoteListing();
    }

    /** Loses the connection again right after a reconnect came through, before the session opened its channels. */
    async reconnectAndLoseItAgain(): Promise<void> {
        this.relay.release();
        await this.session.reconnect();
        await this.session.element.waitForAttribute("data-test-connection-lost", false);
        await this.loseConnection();
        await this.dismissFailedListing();
    }

    /** Lets reconnectWithoutFileTransfer() switch the file transfer of the server off, for logins from now on. */
    async makeFileTransferSwitchable(): Promise<void> {
        const file = `${this.server.homeDirectory}/.ssh/authorized_keys`;
        await this.server.writeFile(file, `${switchableFileTransfer} ${await this.server.readFile(file)}`);
        await this.loseConnection();
        await this.reconnect();
    }

    /** Reconnects to the server while it offers no file transfer, and closes the dialog about that. */
    async reconnectWithoutFileTransfer(): Promise<void> {
        await this.server.run(["touch", `${this.server.homeDirectory}/${noFileTransferFile}`]);
        this.relay.release();
        await this.session.reconnect();
        await this.session.waitUntilReconnected();
        await this.look();
        const dialog = confirmDialog(this.application);
        await dialog.waitUntilOpen();
        await dialog.press("ok");
    }

    /** Cancels the running upload and keeps its partial file. */
    async cancelKeepingPart(): Promise<void> {
        await this.queue.element.element(moreCancelButtonSelector).click();
        await this.chooseInMenu("Cancel and keep partial files");
        await this.waitForCards(keptCardSelector, 1);
    }

    /** Opens another local shell from the menu of the first tab bar. */
    async openLocalShell(name: string): Promise<void> {
        await this.session.element.element(addTabButtonSelector).at(0).click();
        await this.chooseInMenu(name);
    }

    /** Closes the dialog about a directory whose listing was under way at the loss. */
    async dismissFailedListing(): Promise<void> {
        const dialog = confirmDialog(this.application);
        if ((await dialog.question()) !== null)
            await dialog.press("ok");
    }

    /** Uploads the item and waits until some of it reached the server. */
    async startUpload(name: string): Promise<void> {
        const before = this.relay.bytesToTarget;
        await this.fileGrid.openLocalMenu(name);
        await this.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(this.application).press("yes");
        await this.relay.waitForBytesToTarget(before + uploadedBeforeTheLoss, uploadWaitMilliseconds);
    }

    /** The names on the server below the home, with the partial files. */
    async namesOnServer(directory = ""): Promise<string[]> {
        const names = await this.server.run(["ls", "-A", `${this.server.homeDirectory}/${directory}`]);
        return names.toString().split("\n").filter((name) => name !== "");
    }

    /** Waits until the names in the directory on the server are as expected. */
    async waitForNamesOnServer(directory: string, areExpected: (names: string[]) => boolean): Promise<void> {
        const deadline = Date.now() + fileWaitMilliseconds;
        let names = await this.namesOnServer(directory);
        while (!areExpected(names)) {
            if (Date.now() > deadline)
                throw new TimeoutError(`on the server there is still ${names.join(", ") || "nothing"}`);
            await new Promise((resolve) => setTimeout(resolve, filePollMilliseconds));
            names = await this.namesOnServer(directory);
        }
    }

    /** Waits until the partial file of the upload is gone from the server. */
    async waitUntilPartIsGone(directory = ""): Promise<void> {
        await this.waitForNamesOnServer(directory, (names) => !names.includes(uploadName + partialFileSuffix));
    }

    /** How many cards of the queue match the selector. */
    waitForCards(selector: string, count: number): Promise<void> {
        return this.queue.element.element(selector).waitForCount(count, {timeoutMilliseconds: uploadWaitMilliseconds});
    }

    /** Presses the button of the queue with that label. */
    async pressInQueue(label: string): Promise<void> {
        await this.queue.element.element("button", label).click();
    }

    async chooseInMenu(label: string): Promise<void> {
        await this.application.page.element(menuItemSelector, label).click();
    }

    async pageText(): Promise<string> {
        return this.application.page.evaluate<string>("document.body.innerText");
    }

    /** Opens the menu of the local file and waits until it is where it stays, it is measured for a frame before. */
    async openMenuInPlace(): Promise<void> {
        await this.fileGrid.openLocalMenu(localFile);
        await this.application.page.element(menuInPlaceSelector).waitForCount(1);
    }

    /** Shows the local directory next to the home. */
    async showTwoLocalSides(): Promise<void> {
        await this.fileGrid.showOrigin(1, "local");
        await this.fileGrid.item(secondLocal, localDirectory).doubleClick();
        await this.fileGrid.item(secondLocal, nestedFile).waitForCount(1);
    }

    /** Copies the local file into the local directory while the queue is paused, so the copy waits in it. */
    async copyInPausedQueue(): Promise<void> {
        await this.togglePause();
        await this.waitForPaused(true);
        await this.fileGrid.openLocalMenu(localFile);
        await this.fileGrid.chooseMenuEntry(copyToOtherSide);
        await this.waitForCard(localDirectory);
        assert.equal(this.copyExists(), false);
    }

    /** Waits until a card of the shown session's queue names the file, or the directory of a local copy. */
    async waitForCard(name: string): Promise<void> {
        await this.application.page.waitFor(
            `[...document.querySelectorAll(".opq-card")].some((card) => card.textContent.includes(${JSON.stringify(name)})) || null`,
            `a card for ${name}`,
        );
    }

    copyExists(): boolean {
        return fs.existsSync(this.inHome(localDirectory, localFile));
    }

    async togglePause(): Promise<void> {
        await this.queue.element.element(pauseButtonSelector).at(0).click();
    }

    waitForPaused(expected: boolean): Promise<void> {
        return this.queue.element.waitForAttribute(pausedAttribute, expected);
    }

    /** Types a command into what has the focus. */
    async type(command: string): Promise<void> {
        await this.application.page.insertText(command);
        await this.application.page.press("Enter");
    }

    /** What the local shell writes into the file of that name once it ran the command typed. */
    async answerOfShell(command: string, name: string): Promise<string> {
        await this.type(`${command} > '${this.inHome(`${name}.tmp`)}'; mv '${this.inHome(`${name}.tmp`)}' '${this.inHome(name)}'`);
        const deadline = Date.now() + fileWaitMilliseconds;
        while (!fs.existsSync(this.inHome(name))) {
            if (Date.now() > deadline)
                throw new TimeoutError(`the shell did not write ${name}`);
            await new Promise((resolve) => setTimeout(resolve, filePollMilliseconds));
        }
        return fs.readFileSync(this.inHome(name), "utf8");
    }

    /** Waits until one of the terminals of the session shows the text. */
    async waitForTerminalText(text: string): Promise<void> {
        await this.application.page.waitFor(
            `[...globalThis.terminalUtility.terminals.values()].some(({addons}) =>
                addons.serializeAddon.serialize().includes(${JSON.stringify(text)})) || null`,
            `a terminal that shows "${text}"`,
        );
    }

    inHome(...names: string[]): string {
        return path.join(this.home.directory, ...names);
    }
}

new Suite("A session that loses its server and gets it back").define((suite) => {
    suite.test(ConnectedBehindRelay, "a local operation stays paused over the loss and runs without the server", async (fixture) => {
        await fixture.showTwoLocalSides();
        await fixture.copyInPausedQueue();

        await fixture.loseConnection();

        await fixture.waitForPaused(true);
        await fixture.waitForCard(localDirectory);
        assert.equal(fixture.copyExists(), false);
        await fixture.togglePause();
        await fixture.fileGrid.item(secondLocal, localFile).waitForCount(1);
        assert.equal(fs.readFileSync(fixture.inHome(localDirectory, localFile), "utf8"), localText);
    });

    suite.test(ConnectedBehindRelay, "a local operation stays paused over the reconnect and runs after it", async (fixture) => {
        await fixture.showTwoLocalSides();
        await fixture.copyInPausedQueue();
        await fixture.loseConnection();

        await fixture.reconnect();

        await fixture.waitForPaused(true);
        await fixture.waitForCard(localDirectory);
        assert.equal(fixture.copyExists(), false);
        await fixture.togglePause();
        await fixture.fileGrid.item(secondLocal, localFile).waitForCount(1);
    });

    suite.test(ConnectedBehindRelay, "a local operation started without the server is paused and goes on after the reconnect", async (fixture) => {
        await fixture.showTwoLocalSides();
        await fixture.loseConnection();
        await fixture.copyInPausedQueue();

        await fixture.reconnect();

        await fixture.waitForPaused(true);
        await fixture.togglePause();
        await fixture.fileGrid.item(secondLocal, localFile).waitForCount(1);
    });

    for (const [state, prepare] of [
        ["connected", async () => {}],
        ["without its server", (fixture: ConnectedBehindRelay) => fixture.loseConnection()],
    ] as const) {
        suite.test(ConnectedBehindRelay, `closing a session ${state} cancels its local operations`, async (fixture) => {
            await fixture.showTwoLocalSides();
            await fixture.copyInPausedQueue();
            await prepare(fixture);

            await fixture.session.end();

            // The close asks about every operation that is left.
            assert.equal(await fixture.application.exitThrough(() => fixture.application.requestClose()), 0);
            assert.equal(fixture.copyExists(), false);
        });
    }

    suite.test(ConnectedBehindRelay, "an upload the loss interrupted waits for the connection and goes on after the reconnect", async (fixture) => {
        await fixture.startUpload(uploadName);

        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        const [card] = await fixture.queue.element.element(interruptedCardSelector).texts();
        assert.ok(card!.includes(uploadName) && card!.includes(waitsForConnection), card);
        assert.doesNotMatch(card!, /B\/s/, "a speed of an upload that stands still");
        const before = fixture.relay.bytesToTarget;
        await fixture.reconnect();

        await fixture.fileGrid.item(remote, uploadName).waitForCount(1, {timeoutMilliseconds: uploadWaitMilliseconds});
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
        const sent = fixture.relay.bytesToTarget - before;
        assert.ok(sent < uploadSize - uploadedBeforeTheLoss + sentBesidesTheRest, `${sent} bytes, the upload started over`);
        await fixture.waitForCards(interruptedCardSelector, 0);
    });

    suite.test(ConnectedBehindRelay, "a folder is not deleted before the interrupted upload from it went on and ended", async (fixture) => {
        const uploaded = fixture.inHome(localDirectory, uploadName);
        fs.renameSync(fixture.inHome(uploadName), uploaded);
        await fixture.startUpload(localDirectory);
        await fixture.fileGrid.openLocalMenu(localDirectory);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(waitingCardSelector, 1);
        const waiting = async () => (await fixture.queue.element.element(waitingCardSelector).texts()).join();
        assert.ok(!(await waiting()).includes("Scanning"), await waiting());

        await fixture.loseConnection();

        await fixture.waitForCards(interruptedCardSelector, 1);
        await fixture.waitForCard(waitsForOtherConnection);
        assert.ok((await waiting()).includes(waitsForOtherConnection), await waiting());
        assert.ok(fs.existsSync(uploaded));

        await fixture.reconnect();

        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok(!fs.existsSync(uploaded));
        const content = await fixture.server.readFile(`${fixture.server.homeDirectory}/${localDirectory}/${uploadName}`);
        assert.ok(content.equals(variedContent(uploadSize)));
    });

    suite.test(ConnectedBehindRelay, "an upload survives a second loss right after the reconnect", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.loseConnection();

        await fixture.reconnectAndLoseItAgain();

        await fixture.waitForCards(interruptedCardSelector, 1);
        await fixture.reconnect();
        await fixture.fileGrid.item(remote, uploadName).waitForCount(1, {timeoutMilliseconds: uploadWaitMilliseconds});
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
    });

    suite.test(ConnectedBehindRelay, "a directory survives a loss before the server heard of the resume", async (fixture) => {
        fs.renameSync(fixture.inHome(uploadName), fixture.inHome(localDirectory, uploadName));
        await fixture.startUpload(localDirectory);
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        const {page} = fixture.application;
        const resume = await page.holdBackendCalls("SessionManager::resumeInterrupted");
        fixture.relay.release();
        await fixture.session.reconnect();
        await resume.waitForHeld(1);

        fixture.dropServer();
        await resume.release();
        await fixture.session.waitForConnectionLoss();
        await fixture.dismissFailedListing();

        await fixture.waitForCards(interruptedCardSelector, 1);
        await fixture.reconnect();
        await fixture.waitForCards(".opq-card.opq-completed", 1);
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${localDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
    });

    suite.test(ConnectedBehindRelay, "an upload canceled before the new connection heard of it does not go on", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.loseConnection();
        const resume = await fixture.application.page.holdBackendCalls("SessionManager::resumeInterrupted");
        fixture.relay.release();
        await fixture.session.reconnect();
        await resume.waitForHeld(1);

        await fixture.queue.element.element(cancelButtonSelector).click();
        await fixture.waitForCards(interruptedCardSelector, 0);
        await resume.release();

        await fixture.waitForCards(".opq-card", 0);
        await fixture.waitUntilPartIsGone();
        assert.ok(!(await fixture.namesOnServer()).includes(uploadName));
    });

    suite.test(ConnectedBehindRelay, "an upload the new connection cannot go on with says so and can be continued", async (fixture) => {
        await fixture.makeFileTransferSwitchable();
        await fixture.startUpload(uploadName);
        await fixture.loseConnection();

        await fixture.reconnectWithoutFileTransfer();
        await fixture.waitForCards(refusedCardSelector, 1);

        await fixture.server.run(["rm", `${fixture.server.homeDirectory}/${noFileTransferFile}`]);
        await fixture.queue.element.element(continueRefusedSelector).click();
        await fixture.waitForCards(".opq-card.opq-completed", 1);
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
    });

    suite.test(ConnectedBehindRelay, "a delete canceled just before the loss is noticed does not run after the reconnect", async (fixture) => {
        await fixture.togglePause();
        await fixture.waitForPaused(true);
        await fixture.fileGrid.openRemoteMenu(downloadName);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(".opq-card", 1);
        const cancels = await fixture.application.page.holdFutureBackendCalls("::cancel");
        await fixture.queue.element.element(cancelButtonSelector).click();
        await cancels.waitForHeld(1);

        await fixture.loseConnection();
        await cancels.release();

        await fixture.waitForCards(canceledCardSelector, 1);
        await fixture.reconnect();
        await fixture.togglePause();
        await fixture.waitForPaused(false);
        // Runs behind the delete, had it been queued again.
        await fixture.startUpload(uploadName);
        await fixture.waitForCards(".opq-card.opq-running", 1);
        await fixture.waitForCards(canceledCardSelector, 1);
        assert.ok((await fixture.namesOnServer()).includes(downloadName));
    });

    suite.test(ConnectedBehindRelay, "an interrupted delete on the server only goes on when the user continues it", async (fixture) => {
        await fixture.togglePause();
        await fixture.waitForPaused(true);
        await fixture.fileGrid.openRemoteMenu(downloadName);
        await fixture.fileGrid.chooseMenuEntry("Delete");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(".opq-card", 1);
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);

        await fixture.reconnect();
        await fixture.togglePause();
        await fixture.waitForPaused(false);
        await fixture.queue.element.element(continueInterruptedSelector).waitForCount(1);
        // Runs behind the delete, had it been queued again.
        await fixture.startUpload(uploadName);
        await fixture.waitForCards(completedCardSelector, 1);
        await fixture.waitForCards(interruptedCardSelector, 1);
        assert.ok((await fixture.namesOnServer()).includes(downloadName));

        await fixture.queue.element.element(continueInterruptedSelector).click();
        await fixture.waitForCards(completedCardSelector, 2);
        assert.ok(!(await fixture.namesOnServer()).includes(downloadName));
    });

    suite.test(ConnectedBehindRelay, "an interrupted move within the server does not go on and can be asked for again", async (fixture) => {
        const {page} = fixture.application;
        const moveOnServer = async (): Promise<void> => {
            await fixture.fileGrid.remoteItem(downloadName).click();
            await page.press("Control+x");
            await fixture.fileGrid.remoteItem(remoteDirectory).click();
            await page.press("Control+v");
        };
        await fixture.togglePause();
        await fixture.waitForPaused(true);
        await moveOnServer();
        await fixture.waitForCards(".opq-card", 1);
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        const [card] = await fixture.queue.element.element(interruptedCardSelector).texts();
        assert.ok(card!.includes(interruptedForGood), card);

        await fixture.reconnect();
        await fixture.togglePause();
        await fixture.waitForPaused(false);
        await fixture.waitForCards(failedCardSelector, 1);
        await fixture.queue.element.element(`${failedCardSelector} .opq-cancel-btn`).click();
        const dialog = confirmDialog(fixture.application);
        await dialog.waitUntilOpen();
        const reason = await dialog.text();
        assert.ok(reason.includes("cannot go on after the connection was lost"), reason);
        await dialog.press("ok");
        assert.ok((await fixture.namesOnServer()).includes(downloadName));

        await moveOnServer();
        await fixture.fileGrid.remoteItem(downloadName).waitForCount(0);
        assert.deepEqual(await fixture.namesOnServer(remoteDirectory), [downloadName]);
    });

    suite.test(ConnectedBehindRelay, "a copy within the server that is cut off leaves nothing behind after the reconnect", async (fixture) => {
        const {server} = fixture;
        const {page} = fixture.application;
        await server.run(["truncate", "-s", largeCopySize, `${server.homeDirectory}/${downloadName}`]);
        await fixture.fileGrid.remoteItem(downloadName).click();
        await page.press("Control+c");
        await fixture.fileGrid.remoteItem(remoteDirectory).click();
        await page.press("Control+v");
        await fixture.waitForNamesOnServer(remoteDirectory, (names) => names.length === 1);
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        const [unfinished] = await fixture.namesOnServer(remoteDirectory);
        assert.ok(unfinished!.endsWith(partialFileSuffix), unfinished);

        await fixture.reconnect();
        await fixture.waitForCards(failedCardSelector, 1);
        await fixture.waitForNamesOnServer(remoteDirectory, (names) => names.length === 0);
        await fixture.waitForCards(failedCardSelector, 1);
        assert.ok((await fixture.namesOnServer()).includes(downloadName));
    });

    suite.test(ConnectedBehindRelay, "a loss while the directories of a copy are created leaves no unfinished file", async (fixture) => {
        const {server} = fixture;
        const {page} = fixture.application;
        const source = "tree";
        const target = `${remoteDirectory}/${source}`;
        // The directories take longer than it takes to see that a file is being copied.
        const make = 'mkdir "$1" && cd "$1" && truncate -s "$2" 1.bin 2.bin 3.bin && seq "$3" | xargs mkdir';
        await server.run(["sh", "-c", make, "sh", `${server.homeDirectory}/${source}`, largeCopySize, String(manyFiles)]);
        await fixture.fileGrid.remoteItem(downloadName).click();
        await page.press("F5");
        await fixture.fileGrid.remoteItem(source).click();
        await page.press("Control+c");
        await fixture.fileGrid.remoteItem(remoteDirectory).click();
        await page.press("Control+v");
        const isUnfinished = (name: string): boolean => name.endsWith(partialFileSuffix);
        await fixture.waitForNamesOnServer(remoteDirectory, (names) => names.includes(source));
        await fixture.waitForNamesOnServer(target, (names) => names.some(isUnfinished));
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        const cutOff = await fixture.namesOnServer(target);
        assert.ok(cutOff.some(isUnfinished));
        assert.ok(cutOff.length < manyFiles, `${cutOff.length} were there already`);

        await fixture.reconnect();
        await fixture.waitForCards(failedCardSelector, 1);
        await fixture.waitForNamesOnServer(target, (names) => !names.some(isUnfinished));
        assert.equal((await fixture.namesOnServer(source)).length, manyFiles + 3);
    });

    suite.test(ConnectedBehindRelay, "a move within the server that is cut off leaves every file at one place", async (fixture) => {
        const {relay, server} = fixture;
        const {page} = fixture.application;
        const source = "many";
        const make = 'mkdir "$1" "$2" && cd "$1" && for i in $(seq "$3"); do echo "$i" > "$i"; done';
        const [from, to] = [`${server.homeDirectory}/${source}`, `${server.homeDirectory}/${remoteDirectory}/${source}`];
        await server.run(["sh", "-c", make, "sh", from, to, String(manyFiles)]);
        await fixture.fileGrid.remoteItem(downloadName).click();
        await page.press("F5");
        await fixture.fileGrid.remoteItem(source).click();
        await page.press("Control+x");
        await fixture.fileGrid.remoteItem(remoteDirectory).click();
        await page.press("Control+v");
        await confirmDialog(fixture.application).waitUntilOpen();
        const before = relay.bytesToTarget;
        await confirmDialog(fixture.application).press("yes");
        await relay.waitForBytesToTarget(before + sentForSomeMoves, uploadWaitMilliseconds);
        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);

        const left = await fixture.namesOnServer(source);
        const moved = await fixture.namesOnServer(`${remoteDirectory}/${source}`);
        assert.ok(left.length > 0 && moved.length > 0, `${left.length} left, ${moved.length} moved`);
        assert.equal(left.length + moved.length, manyFiles);
        assert.equal(new Set([...left, ...moved]).size, manyFiles);

        await fixture.reconnect();
        await fixture.waitForCards(failedCardSelector, 1);
        assert.deepEqual(await fixture.namesOnServer(source), left);
    });

    suite.test(ConnectedBehindRelay, "a paste the loss swallowed says so and works after the reconnect", async (fixture) => {
        const {page} = fixture.application;
        const dialog = confirmDialog(fixture.application);
        const requests = await page.holdFutureBackendCalls("::sftp::addCopy");
        await fixture.fileGrid.remoteItem(downloadName).click();
        await page.press("Control+x");
        await fixture.fileGrid.remoteItem(remoteDirectory).click();
        await page.press("Control+v");
        await requests.waitForHeld(1);

        await fixture.loseConnection();
        await dialog.waitUntilOpen();
        const swallowed = await dialog.text();
        assert.ok(swallowed.includes("before the copy or move was confirmed"), swallowed);
        await dialog.press("ok");
        await requests.release();

        await fixture.reconnect();
        await fixture.fileGrid.remoteItem(remoteDirectory).click();
        await page.press("Control+v");
        await fixture.fileGrid.remoteItem(downloadName).waitForCount(0);
        assert.deepEqual(await fixture.namesOnServer(remoteDirectory), [downloadName]);
    });

    suite.test(ConnectedBehindRelay, "a Cancel All just before the loss is noticed cancels the upload", async (fixture) => {
        await fixture.startUpload(uploadName);
        const cancels = await fixture.application.page.holdFutureBackendCalls("::cancelAll");
        await fixture.pressInQueue("Cancel All");
        await cancels.waitForHeld(1);

        await fixture.loseConnection();
        await cancels.release();

        await fixture.waitForCards(canceledCardSelector, 1);
        await fixture.reconnect();
        await fixture.waitForCards(".opq-card", 0);
        await fixture.waitUntilPartIsGone();
        assert.ok(!(await fixture.namesOnServer()).includes(uploadName));
    });

    suite.test(ConnectedBehindRelay, "a canceled upload does not claim that the server deleted its partial file", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.queue.element.element(cancelButtonSelector).click();
        await fixture.waitForCards(canceledCardSelector, 1);

        const [note] = await fixture.queue.element.element(noteSelector).texts();
        assert.ok(note!.includes("Cancelled"), note);
        assert.ok(!note!.includes("deleted"), note);
        await fixture.waitUntilPartIsGone();
    });

    suite.test(ConnectedBehindRelay, "discarding a canceled upload leaves the partial file to an upload that uses it", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.cancelKeepingPart();
        await fixture.startUpload(uploadName);

        await fixture.queue.element.element(discardButtonSelector).click();
        await fixture.waitForCards(keptCardSelector, 0);

        await fixture.waitForCards(".opq-card.opq-completed", 1);
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
    });

    suite.test(ConnectedBehindRelay, "an upload discarded right after it was continued does not run", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.cancelKeepingPart();
        const button = (selector: string) => fixture.queue.element.element(selector);
        await button(continueButtonSelector).clickTogetherWith(button(discardButtonSelector));

        await fixture.waitForCards(keptCardSelector, 0);
        await fixture.waitForCards(canceledCardSelector, 1);
        await fixture.waitUntilPartIsGone();
        assert.ok(!(await fixture.namesOnServer()).includes(uploadName));
    });

    suite.test(ConnectedBehindRelay, "a card whose partial file is gone goes even when the loss swallowed the report", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.cancelKeepingPart();
        await fixture.loseConnection();
        await fixture.dismissFailedListing();
        await fixture.queue.element.element(discardButtonSelector).click();
        await fixture.application.page.evaluate(`(() => {
            const functions = globalThis.nui_rpc.frontend;
            globalThis.nui_rpc.frontend = new Proxy(functions, {
                get: (target, name) => String(name).endsWith("::onUnfinishedOperations") ? () => {} : target[name],
            });
            globalThis.__hearReportsAgain = () => { globalThis.nui_rpc.frontend = functions; };
        })()`);
        await fixture.reconnect();
        await fixture.waitUntilPartIsGone();
        await fixture.loseConnection();
        await fixture.application.page.evaluate("globalThis.__hearReportsAgain()");

        await fixture.reconnect();

        await fixture.waitForCards(".opq-card", 0);
    });

    suite.test(ConnectedBehindRelay, "a refused upload can be canceled and its partial file goes with the next connection", async (fixture) => {
        await fixture.makeFileTransferSwitchable();
        await fixture.startUpload(uploadName);
        await fixture.loseConnection();
        await fixture.reconnectWithoutFileTransfer();
        await fixture.waitForCards(refusedCardSelector, 1);

        await fixture.queue.element.element(cancelButtonSelector).click();
        await fixture.waitForCards(canceledCardSelector, 1);
        assert.ok((await fixture.namesOnServer()).includes(uploadName + partialFileSuffix));

        await fixture.loseConnection();
        await fixture.dismissFailedListing();
        await fixture.server.run(["rm", `${fixture.server.homeDirectory}/${noFileTransferFile}`]);
        await fixture.reconnect();
        await fixture.waitForCards(".opq-card", 0);
        await fixture.waitUntilPartIsGone();
    });

    suite.test(ConnectedBehindRelay, "a download the loss interrupted goes on after the reconnect", async (fixture) => {
        await fixture.fileGrid.openRemoteMenu(downloadName);
        await fixture.fileGrid.chooseMenuEntry("Download");
        await confirmDialog(fixture.application).press("yes");
        await fixture.waitForCards(".opq-card.opq-running", 1);

        await fixture.loseConnection();
        await fixture.waitForCards(interruptedCardSelector, 1);
        await fixture.reconnect();

        await fixture.waitForCards(".opq-card.opq-completed", 1);
        assert.ok(fs.readFileSync(fixture.inHome(downloadName)).equals(variedContent(uploadSize)), "the content differs");
    });

    for (const [what, cancel] of [
        ["Cancel", (fixture: ConnectedBehindRelay) => fixture.queue.element.element(cancelButtonSelector).click()],
        ["Cancel All", (fixture: ConnectedBehindRelay) => fixture.pressInQueue("Cancel All")],
    ] as const) {
        suite.test(ConnectedBehindRelay, `${what} of an interrupted upload deletes its partial file on the next connection`, async (fixture) => {
            await fixture.startUpload(uploadName);
            await fixture.loseConnection();

            await cancel(fixture);

            await fixture.waitForCards(canceledCardSelector, 1);
            const [note] = await fixture.queue.element.element(noteSelector).texts();
            assert.ok(note!.includes(deletedLater), note);
            assert.ok((await fixture.namesOnServer()).includes(uploadName + partialFileSuffix));
            // A second one must not forget what is still to do.
            await fixture.pressInQueue("Cancel All");
            await fixture.waitForCards(canceledCardSelector, 1);

            await fixture.reconnect();
            await fixture.waitForCards(".opq-card", 0);
            await fixture.waitUntilPartIsGone();
            assert.ok(!(await fixture.namesOnServer()).includes(uploadName));
        });
    }

    suite.test(ConnectedBehindRelay, "Cancel of an interrupted directory deletes its partial file on the next connection", async (fixture) => {
        fs.renameSync(fixture.inHome(uploadName), fixture.inHome(localDirectory, uploadName));
        await fixture.startUpload(localDirectory);
        await fixture.loseConnection();
        assert.ok((await fixture.namesOnServer(localDirectory)).includes(uploadName + partialFileSuffix));

        await fixture.queue.element.element(cancelButtonSelector).click();
        await confirmDialog(fixture.application).press("yes");

        await fixture.waitForCards(canceledCardSelector, 1);
        await fixture.reconnect();
        await fixture.waitForCards(".opq-card", 0);
        await fixture.waitUntilPartIsGone(localDirectory);
    });

    suite.test(ConnectedBehindRelay, "an interrupted upload canceled keeping its partial file continues once it is connected", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.loseConnection();

        await fixture.queue.element.element(moreCancelButtonSelector).click();
        await fixture.chooseInMenu("Cancel and keep partial files");

        await fixture.waitForCards(keptCardSelector, 1);
        const continueButton = () => fixture.queue.element.element(continueButtonSelector);
        assert.equal(await continueButton().hasAttribute("disabled"), true);
        assert.equal(await continueButton().attribute("title"), notWhileLost);

        await fixture.reconnect();
        await continueButton().waitForAttribute("disabled", false);
        await continueButton().click();
        await fixture.fileGrid.item(remote, uploadName).waitForCount(1, {timeoutMilliseconds: uploadWaitMilliseconds});
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.ok(uploaded.equals(variedContent(uploadSize)), "the content differs");
    });

    suite.test(ConnectedBehindRelay, "the partial file a canceled upload kept can be deleted while the connection is lost", async (fixture) => {
        await fixture.startUpload(uploadName);
        await fixture.queue.element.element(moreCancelButtonSelector).click();
        await fixture.chooseInMenu("Cancel and keep partial files");
        await fixture.waitForCards(keptCardSelector, 1);
        await fixture.loseConnection();
        // The end of the upload lists the directory again.
        await fixture.dismissFailedListing();

        await fixture.queue.element.element(discardButtonSelector).click();

        await fixture.application.page.waitFor(
            `[...document.querySelectorAll("${noteSelector}")].some((note) => note.textContent.includes("${deletedLater}")) || null`,
            "a card that says when the partial file is deleted",
        );
        await fixture.reconnect();
        await fixture.waitForCards(".opq-card", 0);
        await fixture.waitUntilPartIsGone();
    });

    suite.test(ConnectedBehindRelay, "a menu that is open closes with the connection and with the reconnect", async (fixture) => {
        await fixture.openMenuInPlace();
        await fixture.loseConnection();
        await fixture.openMenuInPlace();
        await fixture.reconnect();
        await fixture.fileGrid.openLocalMenu(localFile);
        await fixture.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(fixture.application).press("yes");
        await fixture.fileGrid.item(remote, localFile).waitForCount(1);
    });

    suite.test(ConnectedBehindRelay, "a session can close while one of its menus is open", async (fixture) => {
        const {application} = fixture;
        await fixture.openMenuInPlace();
        await application.page.evaluate(clickEveryTabClose);
        await fixture.session.waitUntilGone();

        const next = await application.connect();
        await (await next.fileGrid())!.waitForRemoteListing();
    });

    suite.test(ConnectedBehindRelay, "an open synchronize dialog closes with the connection", async (fixture) => {
        const {page} = fixture.application;
        await fixture.fileGrid.item(remote, remoteDirectory).click();
        await fixture.fileGrid.item(local, localDirectory).click();
        await fixture.fileGrid.openLocalMenu(localDirectory);
        await fixture.fileGrid.chooseMenuEntry("Synchronize...");
        await page.element(syncTitleSelector, syncTitle).waitForCount(1);

        await fixture.loseConnection();
        await page.element(syncTitleSelector, syncTitle).waitForCount(0);

        await fixture.reconnect();
        await page.element(syncTitleSelector, syncTitle).waitForCount(0);
    });

    suite.test(ConnectedBehindRelay, "a local shell keeps its process and the focus over the loss and the reconnect", async (fixture) => {
        const [, shell] = await fixture.session.terminals();
        await shell!.element.click();
        const shellProcess = await fixture.answerOfShell("echo $$", "before");

        await fixture.loseConnection();
        assert.equal(await fixture.answerOfShell("echo $$", "lost"), shellProcess);

        await fixture.reconnect();
        assert.equal(await fixture.answerOfShell("echo $$", "after"), shellProcess);
    });

    suite.test(ConnectedBehindRelay, "the terminal of the server keeps its text over the loss and the reconnect", async (fixture) => {
        await fixture.waitForTerminalText(serverGreeting);

        await fixture.loseConnection();
        await fixture.waitForTerminalText(serverGreeting);
        await fixture.waitForTerminalText(lostMessage);

        await fixture.reconnect();
        await fixture.waitForTerminalText(lostMessage);
        assert.equal((await fixture.session.terminals()).length, 2);
    });

    suite.test(ConnectedBehindRelay, "local files copied before the loss can be pasted after it and after the reconnect", async (fixture) => {
        await fixture.showTwoLocalSides();
        await fixture.fileGrid.item(local, localFile).click();
        await fixture.application.page.press("Control+c");

        await fixture.loseConnection();
        await fixture.fileGrid.item(secondLocal, nestedFile).click();
        await fixture.application.page.press("Control+v");
        await fixture.fileGrid.item(secondLocal, localFile).waitForCount(1);
        fs.rmSync(fixture.inHome(localDirectory, localFile));

        await fixture.reconnect();
        await fixture.fileGrid.item(secondLocal, nestedFile).click();
        await fixture.application.page.press("Control+v");
        await fixture.fileGrid.item(secondLocal, localFile).waitForCount(1);
        assert.equal(fixture.copyExists(), true);
    });

    suite.test(ConnectedBehindRelay, "files copied from the server cannot be pasted without it, and the app says so", async (fixture) => {
        await fixture.fileGrid.item(remote, remoteDirectory).click();
        await fixture.application.page.press("Control+c");
        await fixture.loseConnection();

        await fixture.fileGrid.item(local, localFile).click();
        await fixture.application.page.press("Control+v");

        const dialog = confirmDialog(fixture.application);
        await dialog.waitUntilOpen();
        assert.ok((await dialog.text()).includes(notWhileLost));
    });

    suite.test(ConnectedBehindRelay, "the path bar suggests local directories while the connection is lost", async (fixture) => {
        await fixture.loseConnection();
        const {page} = fixture.application;

        await fixture.fileGrid.element.element(pathInputSelector).at(local).click();
        await page.press("Control+a");
        await page.type(`${fixture.home.directory}/local f`);

        await page.element(suggestionSelector, fixture.inHome(localDirectory)).waitForCount(1);
        assert.ok(!(await fixture.pageText()).includes("before the setup is complete"));
    });

    suite.test(ConnectedBehindRelay, "a lost session offers no terminal of the server and opens another local shell", async (fixture) => {
        const terminals = () => fixture.session.element.byTestId("terminal");
        const [, shell] = await fixture.session.terminals();
        await shell!.element.click();
        const shellProcess = await fixture.answerOfShell("echo $$", "before");
        await fixture.loseConnection();

        await fixture.session.element.element(addTabButtonSelector).at(0).click();
        assert.equal(await fixture.fileGrid.disabledMenuEntryHint("Terminal"), notWhileLost);
        await fixture.chooseInMenu(shellName);

        await terminals().waitForCount(3);
        await shell!.element.click();
        assert.equal(await fixture.answerOfShell("echo $$", "after"), shellProcess);
        await fixture.waitForTerminalText(serverGreeting);
    });

    suite.test(ConnectedBehindRelay, "a loss before the terminal of the server opened leaves the local shell and the text", async (fixture) => {
        const {page} = fixture.application;
        const [, shell] = await fixture.session.terminals();
        await shell!.element.click();
        const shellProcess = await fixture.answerOfShell("echo $$", "before");
        await fixture.waitForTerminalText(serverGreeting);
        await fixture.loseConnection();
        const creations = await page.holdFutureBackendCalls("::Channel::create");
        fixture.relay.release();
        await fixture.session.reconnect();
        await creations.waitForHeld(1);

        fixture.dropServer();
        await creations.release();
        await fixture.session.waitForConnectionLoss();

        await fixture.waitForTerminalText(serverGreeting);
        await fixture.session.element.byTestId("terminal").waitForCount(2);
        await shell!.element.click();
        assert.equal(await fixture.answerOfShell("echo $$", "after"), shellProcess);
        await fixture.reconnect();
        assert.equal((await fixture.session.terminals()).length, 2);
    });

    suite.test(ConnectedBehindRelay, "a local shell that ended just before the loss is not started again", async (fixture) => {
        const [, shell] = await fixture.session.terminals();
        await shell!.element.click();
        const shellProcess = (await fixture.answerOfShell("echo $$", "process")).trim();

        await fixture.type("exit");
        while (fs.existsSync(`/proc/${shellProcess}`))
            await new Promise((resolve) => setTimeout(resolve, 1));
        await fixture.loseConnection();

        await fixture.session.element.byTestId("terminal").waitForCount(1);
        await fixture.reconnect();
        assert.equal((await fixture.session.terminals()).length, 1);
    });

    suite.test(ConnectedBehindRelay, "a terminal closed before its shell failed to start shows no error", async (fixture) => {
        const {page} = fixture.application;
        const terminals = fixture.session.element.byTestId("terminal");
        const spawns = await page.holdBackendCalls("ProcessStore::spawn");
        await fixture.openLocalShell(shellName);
        await spawns.waitForHeld(1);
        await page.element(`${dockTabSelector}${byAttribute("title", shellName)}`).element(dockTabCloseSelector).click();
        await terminals.waitForCount(2);
        await spawns.answer(0, {error: "of the closed terminal"});

        // The error of a terminal that is still there comes after the one of the closed terminal would have.
        await fixture.openLocalShell(shellName);
        await spawns.waitForHeld(2);
        await spawns.answer(1, {error: "of the open terminal"});
        const dialog = confirmDialog(fixture.application);
        await dialog.waitUntilOpen();
        assert.ok((await dialog.text()).includes("of the open terminal"), await dialog.text());
        await terminals.waitForCount(2);
    });

    suite.test(ConnectedBehindRelay, "a local file that is opening at the loss opens", async (fixture) => {
        const {page} = fixture.application;
        const open = await page.holdBackendCalls("DocumentStore::open");
        await fixture.fileGrid.openLocalMenu(localFile);
        await fixture.chooseInMenu("Open in Editor");
        await open.waitForHeld(1);

        await fixture.loseConnection();
        await open.release();

        await page.element(dockTabLabelSelector, localFile).waitForCount(1);
    });

    suite.test(ConnectedBehindRelay, "Enter in the terminal of the server does not close the session that just lost it", async (fixture) => {
        const [terminal] = await fixture.session.terminals();
        await terminal!.element.click();
        await fixture.application.page.insertText("echo typed");

        await fixture.loseConnection();
        await fixture.application.page.press("Enter");

        await fixture.reconnect();
    });

    suite.test(ConnectedBehindRelay, "the panels and their arrangement stay over the loss and the reconnect", async (fixture) => {
        const {page} = fixture.application;
        const tabs = () => fixture.session.element.element(dockTabLabelSelector).texts();
        const before = await tabs();
        const placesBefore = await page.evaluate<string[]>(arrangement);
        assert.equal(placesBefore.length, 4);

        await fixture.loseConnection();
        assert.deepEqual(await tabs(), before);
        assert.deepEqual(await page.evaluate(arrangement), placesBefore);

        await fixture.reconnect();
        assert.deepEqual(await tabs(), before);
        assert.deepEqual(await page.evaluate(arrangement), placesBefore);
    });

    suite.test(ConnectedBehindRelay, "a terminal behind another tab does not block the page and shows its text later", async (fixture) => {
        const {page} = fixture.application;
        await fixture.waitForTerminalText(serverGreeting);
        await fixture.fileGrid.openInEditor(fixture.home.directory, localFile);
        await page.element(dockTabLabelSelector, "Terminal").waitForCount(1);
        await page.evaluate(longestPause);

        await fixture.loseConnection();
        await fixture.reconnect();

        const pause = await page.evaluate<number>("globalThis.__longestPause");
        assert.ok(pause < tolerablePauseMilliseconds, `the page stood still for ${pause} ms`);
        assert.equal(await page.element(".terminal-channel .xterm").count(), 1, "only the local shell is on the page");
        await page.element(dockTabLabelSelector, "Terminal").click();
        await page.element(".terminal-channel .xterm").waitForCount(2);
        await fixture.waitForTerminalText(serverGreeting);
    });

    suite.test(ConnectedBehindRelay, "a session loses its server while another one is shown", async (fixture) => {
        const {application} = fixture;
        await application.sessionConfigurations.select(shellName);
        const laptop = await application.connect();
        fixture.relay.hold();
        fixture.relay.drop();
        await fixture.session.waitForConnectionLoss();
        assert.equal(await laptop.isSelected(), true);

        await fixture.session.select();
        await fixture.reconnect();

        await fixture.waitForTerminalText(serverGreeting);
        assert.equal(await fixture.session.isSelected(), true);
        assert.deepEqual((await application.sessions.list()).map((open) => open.id), [fixture.session.id, laptop.id]);
    });

    suite.test(ConnectedBehindRelay, "a session that loses its server before it knows its user shows it after the reconnect", async (fixture) => {
        const {application, relay} = fixture;
        const title = await fixture.session.title();
        const userName = await application.page.holdBackendCalls("RpcSystem::getUsername");
        const second = await application.connect();
        await second.terminals();
        await userName.waitForHeld(1);

        relay.hold();
        relay.drop();
        await second.waitForConnectionLoss();
        await userName.release();
        relay.release();
        await second.reconnect();
        await second.waitUntilReconnected();

        await second.waitForTitle(`${title} (1)`);
        const fileGrid = await second.fileGrid();
        await fileGrid!.waitForRemoteListing();
    });

    for (const [state, prepare] of [
        ["connected", async () => {}],
        ["without their server", (fixture: ConnectedBehindRelay) => fixture.loseConnection()],
    ] as const) {
        suite.test(ConnectedBehindRelay, `sessions ${state} close at the same moment`, async (fixture) => {
            const {application} = fixture;
            for (let count = 0; count < 2; ++count) {
                const another = await application.connect();
                if (state !== "connected")
                    await (await another.fileGrid())!.waitForRemoteListing();
            }
            await prepare(fixture);
            const sessions = await application.sessions.list();
            assert.equal(sessions.length, 3);

            await application.page.evaluate(clickEveryTabClose);
            for (const session of sessions)
                await session.waitUntilGone();

            fixture.relay.release();
            const next = await application.connect();
            await (await next.fileGrid())!.waitForRemoteListing();
            await next.end();
            assert.equal(await application.exitThrough(() => application.requestClose()), 0);
        });
    }

    suite.test(ConnectedBehindRelay, "a session loses its server twice and still works", async (fixture) => {
        await fixture.loseConnection();
        await fixture.reconnect();
        await fixture.loseConnection();
        await fixture.reconnect();

        await fixture.fileGrid.waitForRemoteListing();
        await fixture.fileGrid.openLocalMenu(localFile);
        await fixture.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(fixture.application).press("yes");
        await fixture.fileGrid.item(remote, localFile).waitForCount(1);
    });
});
