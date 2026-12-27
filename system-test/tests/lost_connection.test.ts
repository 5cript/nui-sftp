import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {byTestId, confirmDialog, Fixture, shellSession, skipOnboarding, sshSession, Suite, TimeoutError, trustHostKeys} from "../framework/index.ts";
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
/** Takes about ten seconds at the upload limit, the connection is lost meanwhile. */
const uploadSize = 2 * 1024 * 1024;
const uploadLimitKibibytesPerSecond = 192;
/** What the upload sends before the connection is lost, beyond what the session sent before it. */
const uploadedBeforeTheLoss = 256 * 1024;
const uploadWaitMilliseconds = 40_000;
const serverGreeting = "printed by the server";
const lostMessage = "Connection lost";
const copyToOtherSide = "Copy to Other Side";
const pausedAttribute = "data-paused";
/** The first button of the operation queue: Pause, or Continue while it is paused. */
const pauseButtonSelector = ".opq-controls button";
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
        this.relay = await this.startRelay(this.server);
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {
                ...sshSession(home, this.server, this.relay),
                queueOptions: {startInPausedState: false, transferLimitEnabled: true, uploadLimitKibibytesPerSecond},
            };
            configuration.sessions[shellName] = shellSession();
            configuration.sessionLayouts.ssh[layoutName] = layoutWithEverything();
        });
        fs.writeFileSync(this.inHome(localFile), localText);
        fs.mkdirSync(this.inHome(localDirectory));
        fs.writeFileSync(this.inHome(localDirectory, nestedFile), "nested\n");
        fs.writeFileSync(this.inHome(uploadName), Buffer.alloc(uploadSize, "u"));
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

    async loseConnection(): Promise<void> {
        this.relay.hold();
        this.relay.drop();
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

    suite.test(ConnectedBehindRelay, "an upload the loss interrupted goes on after the reconnect", async (fixture) => {
        const before = fixture.relay.bytesToTarget;
        await fixture.fileGrid.openLocalMenu(uploadName);
        await fixture.fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(fixture.application).press("yes");
        await fixture.relay.waitForBytesToTarget(before + uploadedBeforeTheLoss, uploadWaitMilliseconds);

        await fixture.loseConnection();
        await fixture.waitForCard(uploadName);
        await fixture.reconnect();

        await fixture.fileGrid.item(remote, uploadName).waitForCount(1, {timeoutMilliseconds: uploadWaitMilliseconds});
        const uploaded = await fixture.server.readFile(`${fixture.server.homeDirectory}/${uploadName}`);
        assert.equal(uploaded.length, uploadSize);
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

    suite.test(ConnectedBehindRelay, "Enter in the terminal of the server does not close the session that just lost it", async (fixture) => {
        const [terminal] = await fixture.session.terminals();
        await terminal!.element.click();
        await fixture.application.page.insertText("echo typed");

        await fixture.loseConnection();
        await fixture.application.page.press("Enter");

        await fixture.reconnect();
    });

    suite.test(ConnectedBehindRelay, "the panels and their arrangement stay over the loss and the reconnect", async (fixture) => {
        const tabs = () => fixture.session.element.element(dockTabLabelSelector).texts();
        const before = await tabs();

        await fixture.loseConnection();
        assert.deepEqual(await tabs(), before);

        await fixture.reconnect();
        assert.deepEqual(await tabs(), before);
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
