// Two columns that both show the server of the session.
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {byTestId, confirmDialog, Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid, HeldBackendCalls, HeldFutureCalls, Home, Relay, SshServer} from "../framework/index.ts";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondRemote = 2;

const sessionName = "test server";
const file = "file.txt";
const fileContent = "file\n";
const directory = "folder";
/** Only in the directory, tells its listing from the one of the home. */
const innerFile = "inner.txt";
const emptyDirectory = "empty";
const hiddenFile = ".settings";
const localFile = "local.txt";
const desktopFileName = "desktop.txt";
const copyToOtherSide = "Copy to Other Side";
const moveToOtherSide = "Move to Other Side";
const synchronize = "Synchronize...";
const onlyLocalAndRemote = "Only a local and a remote side can be synchronized.";
const cannotCopy = "This server cannot copy files itself.";
const notSaidYet = "The server has not said yet whether it can move and copy files.";
const capabilitiesCall = "::sftp::capabilities";
const listingCall = "::sftp::listDirectory";
const existenceCall = "::sftp::existsBatch";
const originChipSelector = ".nui-file-grid-path-bar .nui-file-grid-origin-chip";
const placeSelector = ".nui-file-grid-places-item";
const sideSelector = ".nui-file-grid-side";
const newMenuSelector = "[id^=nfe-new-]";
const inputSelector = `dialog[open] ${byTestId("input-dialog-input")}`;

/** An application with a session on an SSH server behind a relay, both columns show the home of the server. */
class TwoRemoteSides extends Fixture {
    application!: Application;
    fileGrid!: FileGrid;
    home!: Home;
    relay!: Relay;
    server!: SshServer;
    protected readonly copiesFiles: boolean = true;

    /** Runs before the session connects. */
    protected async beforeConnect(): Promise<void> {}

    override async setup(): Promise<void> {
        this.server = await this.startSshServer({copiesFiles: this.copiesFiles});
        this.relay = await this.startRelay(this.server);
        await this.server.writeFile(this.onServer(file), fileContent);
        await this.server.writeFile(this.onServer(hiddenFile), "hidden\n");
        await this.server.run(["mkdir", this.onServer(directory), this.onServer(emptyDirectory)]);
        await this.server.writeFile(this.onServer(directory, innerFile), "inner\n");
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {
                ...sshSession(home, this.server, this.relay),
                queueOptions: {startInPausedState: false},
            };
        });
        fs.writeFileSync(path.join(this.home.directory, localFile), "local\n");
        await trustHostKeys(this.home, this.server, this.relay);
        this.application = await this.startApplication({home: this.home});
        await this.beforeConnect();
        this.fileGrid = await this.connect();
        await this.showServerTwice();
    }

    /** Opens the session in one more tab, resolves with its file explorer once it lists the home of the server. */
    async connect(): Promise<FileGrid> {
        const fileGrid = await (await this.application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        return fileGrid;
    }

    /** Shows the server in the left column too. */
    async showServerTwice(fileGrid: FileGrid = this.fileGrid): Promise<void> {
        await fileGrid.showOrigin(0, "remote");
        await fileGrid.item(secondRemote, file).waitForCount(1);
    }

    async openDirectory(side: number): Promise<void> {
        await this.fileGrid.item(side, directory).doubleClick();
        await this.fileGrid.item(side, innerFile).waitForCount(1);
    }

    /** Begins to open the directory on the second side, resolves while its listing is still on its way. */
    async beginOpeningDirectory(): Promise<HeldBackendCalls> {
        const listings = await this.application.page.holdOnlyBackendCalls(listingCall);
        await this.fileGrid.item(secondRemote, directory).doubleClick();
        await listings.waitForHeld(1);
        return listings;
    }

    /** Deletes an item of the first side, resolves once it is gone there. A directory with content asks twice. */
    async deleteOnFirstSide(name: string, questions = 1): Promise<void> {
        await this.fileGrid.item(remote, name).click();
        await this.application.page.press("Delete");
        for (let question = 0; question < questions; ++question)
            await confirmDialog(this.application).press("yes");
        await this.fileGrid.item(remote, name).waitForCount(0);
    }

    /** Opens the context menu of an item. */
    async openMenu(side: number, name: string): Promise<void> {
        const item = this.fileGrid.item(side, name);
        await item.click();
        await item.rightClick();
    }

    onServer(...names: string[]): string {
        return [this.server.homeDirectory, ...names].join("/");
    }

    async textOnServer(...names: string[]): Promise<string> {
        return (await this.server.readFile(this.onServer(...names))).toString("utf8");
    }

    /** Types into the open prompt and accepts it. */
    async answerPrompt(text: string): Promise<void> {
        const {page} = this.application;
        await page.element(inputSelector).click();
        await page.press("Control+a");
        await page.type(text);
        await page.press("Enter");
    }

    /** Waits until the file is in the directory and no longer in the home, on the server and in both columns. */
    async waitForMovedFile(): Promise<void> {
        await this.fileGrid.item(secondRemote, file).waitForCount(1);
        await this.fileGrid.item(remote, file).waitForCount(0);
        assert.equal(await this.textOnServer(directory, file), fileContent);
    }

    /** Takes the server away from the session and gives it back, resolves with the file explorer after that. */
    async reconnect(whileLost: (lost: FileGrid) => Promise<void> = async () => {}): Promise<FileGrid> {
        const {session} = this.fileGrid;
        this.relay.hold();
        this.relay.drop();
        await session.waitForConnectionLoss();
        await whileLost(this.fileGrid);
        await session.reconnect();
        this.relay.release();
        await session.waitUntilReconnected();
        const fileGrid = await session.fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        return fileGrid;
    }
}

/** The same, the server moves files but does not copy them. */
class TwoRemoteSidesWithoutCopies extends TwoRemoteSides {
    protected override readonly copiesFiles = false;
}

/** The answer of the server to what it can do stays out until the test lets it through. */
class TwoRemoteSidesWithoutCapabilities extends TwoRemoteSides {
    capabilities!: HeldFutureCalls;

    protected override async beforeConnect(): Promise<void> {
        this.capabilities = await this.application.page.holdFutureBackendCalls(capabilitiesCall);
    }
}

/** The first question what the server can do fails while only one column shows it. */
class TwoRemoteSidesAfterFailedCapabilities extends TwoRemoteSidesWithoutCapabilities {
    override async showServerTwice(): Promise<void> {
        await this.capabilities.waitForHeld(1);
        await this.capabilities.answerFirst({error: "no such channel"});
        await super.showServerTwice();
    }
}

new Suite("The server in both columns of the file explorer").define((suite) => {
    suite.test(TwoRemoteSides, "a second side of the server starts in the directory of the first one", async (fixture) => {
        const {fileGrid} = fixture;
        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "remote"]);
        assert.ok(!(await fileGrid.offersSwap(0)));

        const other = await fixture.connect();
        await other.item(remote, directory).doubleClick();
        await other.item(remote, innerFile).waitForCount(1);
        await other.showOrigin(0, "remote");

        await other.item(secondRemote, innerFile).waitForCount(1);
        const sides = other.element.element(sideSelector);
        assert.equal(
            await sides.at(secondRemote).element(originChipSelector).attribute("title"),
            await sides.at(remote).element(originChipSelector).attribute("title"),
        );
        // The server answers each side for itself where its places are.
        for (const side of [remote, secondRemote])
            await sides.at(side).element(placeSelector, "Home").waitForCount(1);
        assert.deepEqual(await sides.at(secondRemote).element(placeSelector).texts(), await sides.at(remote).element(placeSelector).texts());
    });

    suite.test(TwoRemoteSides, "a column goes back to the local side and keeps the directory of the server", async (fixture) => {
        const {fileGrid} = fixture;
        await fixture.openDirectory(secondRemote);
        await fileGrid.showOrigin(0, "local");
        assert.deepEqual(await fileGrid.sidesByColumn(), [local, remote]);

        await fileGrid.showOrigin(0, "remote");

        assert.deepEqual(await fileGrid.sidesByColumn(), [secondRemote, remote]);
        await fileGrid.item(secondRemote, innerFile).waitForCount(1);
        await fileGrid.item(remote, file).waitForCount(1);
    });

    suite.test(TwoRemoteSides, "a file is copied to the other side from the context menu", async (fixture) => {
        const {fileGrid} = fixture;
        await fixture.openDirectory(secondRemote);
        await fixture.openMenu(remote, file);
        await fileGrid.chooseMenuEntry(copyToOtherSide);

        await fileGrid.item(secondRemote, file).waitForCount(1);
        assert.equal(await fixture.textOnServer(directory, file), fileContent);
        assert.equal(await fixture.textOnServer(file), fileContent);
    });

    for (const fixtureClass of [TwoRemoteSides, TwoRemoteSidesWithoutCopies]) {
        const server = fixtureClass === TwoRemoteSides ? "a server that copies" : "a server that does not copy";
        suite.test(fixtureClass, `a file is moved to the other side from the context menu on ${server}`, async (fixture) => {
            await fixture.openDirectory(secondRemote);
            await fixture.openMenu(remote, file);
            await fixture.fileGrid.chooseMenuEntry(moveToOtherSide);
            await fixture.waitForMovedFile();
        });
    }

    for (const entry of [copyToOtherSide, moveToOtherSide]) {
        suite.test(TwoRemoteSides, `"${entry}" goes to the directory the other side is still opening`, async (fixture) => {
            const {fileGrid} = fixture;
            const listings = await fixture.beginOpeningDirectory();
            await fixture.openMenu(remote, file);
            await fileGrid.chooseMenuEntry(entry);
            await listings.release();

            await fileGrid.item(secondRemote, innerFile).waitForCount(1);
            await fileGrid.item(secondRemote, file).waitForCount(1);
            assert.equal(await fixture.textOnServer(directory, file), fileContent);
            await fileGrid.item(remote, file).waitForCount(entry === copyToOtherSide ? 1 : 0);
            assert.equal(await fileGrid.item(remote, "file (copy).txt").count(), 0);
        });
    }

    suite.test(TwoRemoteSides, "nothing goes to a directory the other side fails to open", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const dialog = confirmDialog(application);
        const checks = await application.page.holdOnlyBackendCalls(existenceCall);
        const listings = await fixture.beginOpeningDirectory();
        await fixture.openMenu(remote, file);
        await fileGrid.chooseMenuEntry(moveToOtherSide);
        await checks.waitForHeld(1);
        // Only the listing fails, the file could be moved there.
        await listings.answer(0, {success: false, error: "the listing failed", isGone: false});
        await dialog.press("ok");

        await checks.release();

        await dialog.waitUntilOpen();
        assert.ok((await dialog.text()).includes(fixture.onServer(directory)));
        await dialog.press("ok");
        assert.equal(await fixture.textOnServer(file), fileContent);
        assert.ok(!(await server.run(["ls", fixture.onServer(directory)])).includes(file));
    });

    suite.test(TwoRemoteSides, "a file dropped on the other side moves there", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.openDirectory(secondRemote);
        await fileGrid.item(remote, file).click();
        const drag = await fileGrid.item(remote, file).startDrag();
        assert.equal(await drag.over(fileGrid.item(secondRemote, innerFile)), "move");
        await fileGrid.dropHint(secondRemote, `Move or copy to ${fixture.onServer(directory)}`).waitForCount(1);
        await drag.drop();
        await confirmDialog(application).press("yes");
        await fixture.waitForMovedFile();
    });

    suite.test(TwoRemoteSides, "a cut file pasted on the other side moves there", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.openDirectory(secondRemote);
        await fileGrid.item(remote, file).click();
        await application.page.press("Control+x");
        await fileGrid.item(secondRemote, innerFile).click();
        await application.page.press("Control+v");
        await fixture.waitForMovedFile();
    });

    suite.test(TwoRemoteSidesWithoutCopies, "the menu says that the server cannot copy to the other side", async (fixture) => {
        await fixture.openMenu(remote, file);
        assert.equal(await fixture.fileGrid.disabledMenuEntryHint(copyToOtherSide), cannotCopy);
    });

    suite.test(TwoRemoteSidesWithoutCapabilities, "both sides move files once the server said that it can", async (fixture) => {
        const {capabilities, fileGrid} = fixture;
        await capabilities.waitForHeld(1);
        await fixture.openDirectory(secondRemote);
        await fixture.openMenu(remote, file);
        for (const entry of [copyToOtherSide, moveToOtherSide])
            assert.ok((await fileGrid.disabledMenuEntryHint(entry))?.startsWith(notSaidYet), entry);
        await fileGrid.closeMenu();

        // The capabilities are answered before the listing that is asked for after them.
        await capabilities.release();
        await fileGrid.item(secondRemote, "..").doubleClick();
        await fileGrid.item(secondRemote, file).waitForCount(1);
        await fixture.openDirectory(secondRemote);

        await fixture.openMenu(remote, file);
        await fileGrid.chooseMenuEntry(moveToOtherSide);
        await fixture.waitForMovedFile();
        await fixture.openMenu(secondRemote, file);
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await fileGrid.item(remote, file).waitForCount(1);
    });

    suite.test(TwoRemoteSidesAfterFailedCapabilities, "the listing of the second side asks the server again what it can do", async (fixture) => {
        const {capabilities, fileGrid} = fixture;
        await capabilities.waitForHeld(1);
        await capabilities.release();
        // Listed after the capabilities were answered.
        await fixture.openDirectory(secondRemote);

        await fixture.openMenu(remote, file);
        await fileGrid.chooseMenuEntry(moveToOtherSide);
        await fixture.waitForMovedFile();
    });

    suite.test(TwoRemoteSides, "there is nothing to download or synchronize between two sides of the server", async (fixture) => {
        const {fileGrid} = fixture;
        await fileGrid.item(secondRemote, directory).click();
        await fixture.openMenu(remote, directory);
        const labels = await fileGrid.menuLabels();
        assert.deepEqual(labels.filter((label) => label.startsWith("Download")), []);
        assert.equal(await fileGrid.disabledMenuEntryHint(synchronize), onlyLocalAndRemote);
        await fileGrid.closeMenu();

        await fileGrid.otherColumnButton(secondRemote).click();
        await fixture.openMenu(secondRemote, file);
        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.home.directory}`);
    });

    suite.test(TwoRemoteSides, "a file dropped from the desktop is uploaded to the side it hits", async (fixture) => {
        const {application, fileGrid} = fixture;
        const desktopFile = path.join(fixture.home.directory, desktopFileName);
        fs.writeFileSync(desktopFile, "desktop\n");
        await fixture.openDirectory(secondRemote);

        await fileGrid.dropFromDesktop(secondRemote, desktopFile);
        await confirmDialog(application).press("yes");

        await fileGrid.item(secondRemote, desktopFileName).waitForCount(1);
        assert.equal(await fixture.textOnServer(directory, desktopFileName), "desktop\n");
        assert.equal(await fileGrid.item(remote, desktopFileName).count(), 0);
    });

    suite.test(TwoRemoteSides, "what one side creates, renames, copies or deletes shows on the other one", async (fixture) => {
        const {application, fileGrid} = fixture;
        const {page} = application;
        const onBothSides = async (name: string, count: number): Promise<void> => {
            for (const side of [remote, secondRemote])
                await fileGrid.item(side, name).waitForCount(count);
        };
        await fileGrid.element.element(sideSelector).at(remote).element(newMenuSelector).click();
        await fileGrid.chooseMenuEntry("File");
        await fixture.answerPrompt("new.txt");
        await onBothSides("new.txt", 1);

        await fileGrid.item(secondRemote, "new.txt").click();
        await page.press("F2");
        await fixture.answerPrompt("renamed.txt");
        await onBothSides("renamed.txt", 1);
        await onBothSides("new.txt", 0);

        await fixture.openMenu(remote, file);
        await fileGrid.disabledMenuEntry(moveToOtherSide).waitForCount(1);
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await onBothSides("file (copy).txt", 1);

        await fileGrid.item(remote, "renamed.txt").click();
        await page.press("Delete");
        await confirmDialog(application).press("yes");
        await onBothSides("renamed.txt", 0);
    });

    suite.test(TwoRemoteSides, "a side whose directory was deleted on the other one shows the parent directory", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.item(secondRemote, emptyDirectory).doubleClick();
        await fileGrid.item(secondRemote, file).waitForCount(0);

        await fileGrid.item(remote, emptyDirectory).click();
        await application.page.press("Delete");
        await confirmDialog(application).press("yes");

        await fileGrid.item(secondRemote, file).waitForCount(1);
        await fileGrid.item(secondRemote, emptyDirectory).waitForCount(0);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(TwoRemoteSides, "a second side starts in the parent of a directory that is gone", async (fixture) => {
        const {application, server} = fixture;
        const other = await fixture.connect();
        await other.item(remote, directory).doubleClick();
        await other.item(remote, innerFile).waitForCount(1);
        await server.run(["rm", "-r", fixture.onServer(directory)]);

        await other.showOrigin(0, "remote");

        await other.item(secondRemote, file).waitForCount(1);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(TwoRemoteSides, "a side that never opened a directory shows its error only once", async (fixture) => {
        const {application, server} = fixture;
        const other = await fixture.connect();
        await other.item(remote, directory).doubleClick();
        await other.item(remote, innerFile).waitForCount(1);
        await server.run(["chmod", "000", fixture.onServer(directory)]);
        await other.showOrigin(0, "remote");
        const dialog = confirmDialog(application);
        await dialog.press("ok");
        await server.run(["chmod", "755", fixture.onServer(directory)]);

        await other.item(remote, innerFile).click();
        await application.page.press("Delete");
        await dialog.press("yes");

        await other.item(remote, innerFile).waitForCount(0);
        assert.equal(await dialog.question(), null);
    });

    suite.test(TwoRemoteSides, "going back leads past a directory that is gone", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.server.writeFile(fixture.onServer(emptyDirectory, "kept.txt"), "kept\n");
        await fixture.openMenu(secondRemote, directory);
        await fileGrid.chooseMenuEntry("Add to Favorites");
        await fileGrid.item(secondRemote, emptyDirectory).doubleClick();
        await fileGrid.item(secondRemote, "kept.txt").waitForCount(1);
        await fileGrid.favorite(secondRemote, directory).click();
        await fileGrid.item(secondRemote, innerFile).waitForCount(1);
        await fixture.deleteOnFirstSide(directory, 2);
        await fileGrid.item(secondRemote, file).click();

        await application.page.press("Backspace");

        await fileGrid.item(secondRemote, "kept.txt").waitForCount(1);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(TwoRemoteSides, "going back leads nowhere when all of it is gone", async (fixture) => {
        const {application, fileGrid} = fixture;
        const deep = "deep";
        await fixture.server.run(["mkdir", fixture.onServer(directory, deep)]);
        await fixture.openDirectory(secondRemote);
        await fileGrid.item(secondRemote, deep).doubleClick();
        await fileGrid.item(secondRemote, innerFile).waitForCount(0);
        await fileGrid.item(secondRemote, "..").doubleClick();
        await fileGrid.item(secondRemote, innerFile).waitForCount(1);
        await fixture.deleteOnFirstSide(directory, 2);
        await fileGrid.item(secondRemote, file).click();

        await application.page.press("Backspace");

        // Listed after anything the key would have asked for.
        await fileGrid.item(secondRemote, emptyDirectory).doubleClick();
        await fileGrid.item(secondRemote, file).waitForCount(0);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(TwoRemoteSides, "going back to a directory that is gone shows its parent", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const deep = "deep";
        await server.run(["mkdir", fixture.onServer(directory, deep)]);
        await fixture.openDirectory(secondRemote);
        await fileGrid.item(secondRemote, deep).doubleClick();
        await fileGrid.item(secondRemote, innerFile).waitForCount(0);
        await fileGrid.element.element(sideSelector).at(secondRemote).element(placeSelector, "Home").click();
        await fileGrid.item(secondRemote, file).waitForCount(1);
        await server.run(["rmdir", fixture.onServer(directory, deep)]);
        await fileGrid.item(secondRemote, file).click();

        await application.page.press("Backspace");

        await fileGrid.item(secondRemote, innerFile).waitForCount(1);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(TwoRemoteSides, "going back works after a directory could not be opened", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const closed = "closed";
        await server.run(["mkdir", "-m", "000", fixture.onServer(directory, closed)]);
        await fixture.openDirectory(secondRemote);
        await fileGrid.item(secondRemote, closed).doubleClick();
        await confirmDialog(application).press("ok");
        await fileGrid.item(secondRemote, innerFile).click();

        await application.page.press("Backspace");

        await fileGrid.item(secondRemote, file).waitForCount(1);
    });

    suite.test(TwoRemoteSides, "going back works after the side was refreshed", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.openDirectory(secondRemote);
        await fixture.deleteOnFirstSide(emptyDirectory);
        await fixture.openMenu(remote, file);
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await fileGrid.item(secondRemote, file).waitForCount(1);
        await fileGrid.item(secondRemote, innerFile).click();

        await application.page.press("Backspace");

        await fileGrid.item(secondRemote, directory).waitForCount(1);
    });

    suite.test(TwoRemoteSides, "each side of the server has its own view and hidden files, also after a restart", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.item(secondRemote, file).click();
        await application.page.press("Control+h");
        await fileGrid.item(secondRemote, hiddenFile).waitForCount(1);
        await fileGrid.chooseView(secondRemote, "Tiles");
        await fileGrid.tilesView(secondRemote).waitForCount(1);
        assert.equal(await fileGrid.item(remote, hiddenFile).count(), 0);
        assert.equal(await fileGrid.tilesView(remote).count(), 0);

        await application.stop();
        await application.start();
        const restarted = await fixture.connect();
        await restarted.showOrigin(0, "remote");

        await restarted.tilesView(secondRemote).waitForCount(1);
        await restarted.tileName(secondRemote, hiddenFile).waitForCount(1);
        assert.equal(await restarted.item(remote, hiddenFile).count(), 0);
        assert.equal(await restarted.tilesView(remote).count(), 0);
        await restarted.showOrigin(1, "local");
        await restarted.showOrigin(0, "local");
        assert.equal(await restarted.tilesView(local).count(), 0);
    });

    suite.test(TwoRemoteSides, "a view picked on the second side of the server is also there in another session", async (fixture) => {
        const {fileGrid} = fixture;
        const other = await fixture.connect();
        await fixture.showServerTwice(other);

        await other.chooseView(secondRemote, "Tiles");

        await fileGrid.tilesView(secondRemote).waitForCount(1);
        assert.equal(await fileGrid.tilesView(remote).count(), 0);
        assert.equal(await other.tilesView(remote).count(), 0);
    });

    suite.test(TwoRemoteSides, "a favorite added on one side is on the other one too", async (fixture) => {
        const {fileGrid} = fixture;
        await fixture.openMenu(secondRemote, directory);
        await fileGrid.chooseMenuEntry("Add to Favorites");

        await fileGrid.favorite(remote, directory).waitForCount(1);
        await fileGrid.favorite(secondRemote, directory).waitForCount(1);
    });

    suite.test(TwoRemoteSides, "a reconnect brings back both sides, their directories and what was copied", async (fixture) => {
        const {application} = fixture;
        await fixture.openDirectory(secondRemote);
        await fixture.fileGrid.item(secondRemote, innerFile).click();
        await application.page.press("Control+c");

        const reconnected = await fixture.reconnect(async (lost) => {
            await lost.waitForBlocked(remote, true);
            await lost.waitForBlocked(secondRemote, true);
        });

        assert.deepEqual(await reconnected.sidesByColumn(), [secondRemote, remote]);
        assert.deepEqual([await reconnected.isBlocked(remote), await reconnected.isBlocked(secondRemote)], [false, false]);
        await reconnected.item(secondRemote, innerFile).waitForCount(1);
        await reconnected.item(remote, file).click();
        await application.page.press("Control+v");
        await reconnected.item(remote, innerFile).waitForCount(1);
        assert.equal(await fixture.textOnServer(innerFile), "inner\n");
    });

    suite.test(TwoRemoteSides, "a directory of the server that is gone after a reconnect gives way to its parent", async (fixture) => {
        await fixture.openDirectory(secondRemote);

        const reconnected = await fixture.reconnect(async () => {
            await fixture.server.run(["rm", "-r", fixture.onServer(directory)]);
        });

        await reconnected.item(secondRemote, file).waitForCount(1);
        await reconnected.item(secondRemote, directory).waitForCount(0);
        assert.equal(await confirmDialog(fixture.application).question(), null);
    });
});
