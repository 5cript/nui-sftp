import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Drag, Fixture, skipOnboarding, sleep, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, FileGrid} from "../framework/index.ts";

const localFile = "local.txt";
const localDirectory = "local folder";
const remoteFile = "remote.txt";
const remoteDirectory = "remote folder";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondLocal = 2;
const refreshButtonSelector = ".nui-file-grid-path-bar button";

const desktopFileName = "desktop.txt";
const refusedDrop = "This cannot be dropped here";
const refusedHintSelector = ".nui-file-grid-drop-hint-refused";
const highlightedItemSelector = ".drop-hovered";
const linkAddress = "https://example.org/page";

const fileTimeoutMilliseconds = 5_000;
const filePollMilliseconds = 20;

/** Waits until the file has the text. */
async function waitForFile(file: string, text: string): Promise<void> {
    const deadline = Date.now() + fileTimeoutMilliseconds;
    const read = (): string | null => (fs.existsSync(file) ? fs.readFileSync(file, "utf8") : null);
    while (read() !== text && Date.now() < deadline)
        await sleep(filePollMilliseconds);
    assert.equal(read(), text);
}

/** An application with a session on an SSH server. Each side lists a file and a directory with names of its own. */
class ConnectedToServer extends Fixture {
    application!: Application;
    fileGrid!: FileGrid;
    localHome!: string;
    remoteHome!: string;
    /** A file below a directory no side lists. */
    desktopFile!: string;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        this.remoteHome = server.homeDirectory;
        await server.writeFile(`${server.homeDirectory}/${remoteFile}`, "remote\n");
        await server.run(["mkdir", `${server.homeDirectory}/${remoteDirectory}`]);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions["test server"] = {
                ...sshSession(home, server),
                queueOptions: {startInPausedState: false},
            };
        });
        this.localHome = home.directory;
        fs.writeFileSync(path.join(this.localHome, localFile), "local\n");
        fs.mkdirSync(path.join(this.localHome, localDirectory));
        this.desktopFile = path.join(this.localHome, "desktop", desktopFileName);
        fs.mkdirSync(path.dirname(this.desktopFile));
        fs.writeFileSync(this.desktopFile, "desktop\n");
        await trustHostKeys(home, server);
        this.application = await this.startApplication({home});
        this.fileGrid = await this.connect();
    }

    /** Opens a session and resolves its file explorer once both sides list their files. */
    async connect(): Promise<FileGrid> {
        const fileGrid = await (await this.application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        await fileGrid.localItem(localFile).waitForCount(1);
        return fileGrid;
    }

    /** Waits until the side of the drop says what a drop does, and checks that the other one says nothing. */
    async waitForDropHint(side: number, text: string): Promise<void> {
        await this.fileGrid.dropHint(side, text).waitForCount(1);
        await this.fileGrid.dropHint(side === local ? remote : local).waitForCount(0);
    }

    /** Waits until the side says in the color of an error that it does not take the drop. */
    async waitForRefusedDrop(side: number): Promise<void> {
        await this.waitForDropHint(side, refusedDrop);
        await this.fileGrid.element.element(refusedHintSelector).waitForCount(1);
        await this.fileGrid.element.element(highlightedItemSelector).waitForCount(0);
    }

    async waitForNoDropHint(): Promise<void> {
        await this.fileGrid.dropHint(local).waitForCount(0);
        await this.fileGrid.dropHint(remote).waitForCount(0);
    }
}

new Suite("Drag and drop, cut and paste in the file explorer").define((suite) => {
    suite.test(ConnectedToServer, "a local file dropped on a local directory moves there", async ({application, fileGrid, localHome}) => {
        await fileGrid.localItem(localFile).click();

        assert.equal(await fileGrid.localItem(localFile).dragOnto(fileGrid.localItem(localDirectory)), "move");
        await confirmDialog(application).waitForFocus("yes");
        await confirmDialog(application).press("yes");

        await fileGrid.localItem(localFile).waitForCount(0);
        assert.equal(fs.readFileSync(path.join(localHome, localDirectory, localFile), "utf8"), "local\n");
    });

    suite.test(ConnectedToServer, "a local file dragged with Ctrl is copied", async ({application, fileGrid, localHome}) => {
        await fileGrid.localItem(localFile).click();
        const target = fileGrid.localItem(localDirectory);

        assert.equal(await fileGrid.localItem(localFile).dragOnto(target, ["Control"]), "copy");
        await confirmDialog(application).waitForFocus("no");
        await confirmDialog(application).press("no");

        await waitForFile(path.join(localHome, localDirectory, localFile), "local\n");
        assert.ok(fs.existsSync(path.join(localHome, localFile)));
    });

    suite.test(ConnectedToServer, "a local file dropped on the remote side is uploaded", async ({application, fileGrid}) => {
        await fileGrid.localItem(localFile).click();

        assert.equal(await fileGrid.localItem(localFile).dragOnto(fileGrid.remoteItem(remoteFile)), "copy");
        await confirmDialog(application).press("yes");

        await fileGrid.remoteItem(localFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a remote file dropped on the local side is downloaded", async ({application, fileGrid, localHome}) => {
        await fileGrid.remoteItem(remoteFile).click();

        assert.equal(await fileGrid.remoteItem(remoteFile).dragOnto(fileGrid.localItem(localFile)), "copy");
        await confirmDialog(application).press("yes");

        await fileGrid.localItem(remoteFile).waitForCount(1);
        assert.equal(fs.readFileSync(path.join(localHome, remoteFile), "utf8"), "remote\n");
    });

    suite.test(ConnectedToServer, "a swap of the columns does not change who takes a drop", async ({application, fileGrid}) => {
        await fileGrid.swapSides(0);
        await fileGrid.localItem(localFile).click();

        assert.equal(await fileGrid.localItem(localFile).dragOnto(fileGrid.remoteItem(remoteFile)), "copy");
        await confirmDialog(application).press("yes");

        await fileGrid.remoteItem(localFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a cut local file pasted into a local directory moves there", async ({application, fileGrid, localHome}) => {
        await fileGrid.localItem(localFile).click();
        await application.page.press("Control+x");
        await fileGrid.localItem(localDirectory).click();
        await application.page.press("Control+v");

        await fileGrid.localItem(localFile).waitForCount(0);
        await waitForFile(path.join(localHome, localDirectory, localFile), "local\n");
    });

    suite.test(ConnectedToServer, "a copied local file pasted on the remote side is uploaded", async ({application, fileGrid, localHome}) => {
        await fileGrid.localItem(localFile).click();
        await application.page.press("Control+c");
        await fileGrid.remoteItem(remoteFile).click();
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fileGrid.remoteItem(localFile).waitForCount(1);
        assert.ok(fs.existsSync(path.join(localHome, localFile)));
    });

    suite.test(ConnectedToServer, "a copied remote file pasted on the local side is downloaded", async ({application, fileGrid, localHome}) => {
        await fileGrid.remoteItem(remoteFile).click();
        await application.page.press("Control+c");
        await fileGrid.localItem(localFile).click();
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fileGrid.localItem(remoteFile).waitForCount(1);
        await waitForFile(path.join(localHome, remoteFile), "remote\n");
    });

    // The sessions list different directories, a drop that finds the wrong one leaves its file in the other directory.
    suite.test(ConnectedToServer, "a file dropped from the desktop is copied to the local side it hits", async (fixture) => {
        const {application, fileGrid, localHome} = fixture;
        await fixture.connect();
        await fileGrid.session.select();
        await fileGrid.doubleClickLocal(localDirectory);
        await fileGrid.localItem(localFile).waitForCount(0);

        await fileGrid.dropFromDesktop("local", fixture.desktopFile);
        await confirmDialog(application).waitForFocus("no");
        await confirmDialog(application).press("no");

        await waitForFile(path.join(localHome, localDirectory, desktopFileName), "desktop\n");
        assert.ok(fs.existsSync(fixture.desktopFile));
        assert.ok(!fs.existsSync(path.join(localHome, desktopFileName)));
    });

    suite.test(ConnectedToServer, "a file dropped from the desktop is uploaded by the remote side it hits", async (fixture) => {
        const {application, fileGrid} = fixture;
        const other = await fixture.connect();
        await fileGrid.session.select();
        await fileGrid.doubleClickRemote(remoteDirectory);
        await fileGrid.remoteItem(remoteFile).waitForCount(0);
        // The side takes the drop also while another session is in front.
        await other.session.select();

        await fileGrid.dropFromDesktop("remote", fixture.desktopFile);
        await confirmDialog(application).press("yes");

        await fileGrid.remoteItem(desktopFileName).waitForCount(1);
        assert.ok(fs.existsSync(fixture.desktopFile));
        await other.remoteItem(desktopFileName).waitForCount(0);
    });

    suite.test(ConnectedToServer, "the file explorer of another session takes no items", async (fixture) => {
        const {fileGrid} = fixture;
        const other = await fixture.connect();
        await fileGrid.session.select();
        await fileGrid.localItem(localFile).click();

        const drag = await fileGrid.localItem(localFile).startDrag();
        await other.session.selectDuringDrag();
        assert.equal(await drag.over(other.localItem(localDirectory)), "none");
        assert.equal(await drag.over(other.remoteItem(remoteDirectory)), "none");
        await other.dropHint(local).waitForCount(0);
        await other.dropHint(remote).waitForCount(0);
        await drag.drop();
    });

    suite.test(ConnectedToServer, "a drag names what a drop does and the directory it goes to", async (fixture) => {
        const {application, fileGrid, localHome, remoteHome} = fixture;
        await fileGrid.localItem(localFile).click();
        const drag = await fileGrid.localItem(localFile).startDrag();

        await drag.over(fileGrid.remoteItem(remoteFile));
        await fixture.waitForDropHint(remote, `Upload to ${remoteHome}`);
        await drag.over(fileGrid.remoteItem(remoteDirectory));
        await fixture.waitForDropHint(remote, `Upload to ${remoteHome}/${remoteDirectory}`);
        await drag.over(fileGrid.localItem(localDirectory));
        await fixture.waitForDropHint(local, `Move or copy to ${localHome}/${localDirectory}`);

        await drag.drop();
        await fixture.waitForNoDropHint();
        await confirmDialog(application).press("cancel");
    });

    suite.test(ConnectedToServer, "a drag of a remote file names the directory of either side it goes to", async (fixture) => {
        const {application, fileGrid, localHome, remoteHome} = fixture;
        await fileGrid.remoteItem(remoteFile).click();
        const drag = await fileGrid.remoteItem(remoteFile).startDrag();

        await drag.over(fileGrid.localItem(localDirectory));
        await fixture.waitForDropHint(local, `Download to ${localHome}/${localDirectory}`);
        await drag.over(fileGrid.remoteItem(remoteDirectory));
        await fixture.waitForDropHint(remote, `Move or copy to ${remoteHome}/${remoteDirectory}`);

        await drag.over(fileGrid.localItem(localFile));
        await drag.drop();
        await fixture.waitForNoDropHint();
        await confirmDialog(application).press("no");
    });

    suite.test(ConnectedToServer, "a drag shows no hint where a drop does nothing", async (fixture) => {
        const {fileGrid, localHome} = fixture;
        await fileGrid.localItem(localDirectory).click();
        const drag = await fileGrid.localItem(localDirectory).startDrag();

        await drag.over(fileGrid.remoteItem(remoteFile));
        await fileGrid.dropHint(remote).waitForCount(1);
        await drag.over(fileGrid.localItem(localFile));
        await fixture.waitForNoDropHint();
        await drag.over(fileGrid.localItem(localFile), ["Control"]);
        await fixture.waitForDropHint(local, `Move or copy to ${localHome}`);
        await drag.over(fileGrid.localItem(localDirectory), ["Control"]);
        await fixture.waitForNoDropHint();

        await drag.drop();
    });

    suite.test(ConnectedToServer, "a drag of a file from the desktop names what each side does with it", async (fixture) => {
        const {application, fileGrid, localHome, remoteHome} = fixture;
        const drag = new Drag(application.page, {items: [], files: [fixture.desktopFile], dragOperationsMask: 1}, {x: 0, y: 0});

        await drag.over(fileGrid.localItem(localFile));
        await fixture.waitForDropHint(local, `Move or copy to ${localHome}`);
        await drag.over(fileGrid.remoteItem(remoteDirectory));
        await fixture.waitForDropHint(remote, `Upload to ${remoteHome}/${remoteDirectory}`);
        await drag.over(fileGrid.element.element(refreshButtonSelector).at(0));
        await fixture.waitForNoDropHint();
    });

    suite.test(ConnectedToServer, "a link dragged from a browser is refused by both sides", async (fixture) => {
        const {application, fileGrid} = fixture;
        const link = {
            items: [
                {mimeType: "text/uri-list", data: linkAddress},
                {mimeType: "text/plain", data: linkAddress},
                {mimeType: "text/html", data: `<a href="${linkAddress}">page</a>`},
            ],
            files: [],
            dragOperationsMask: 1,
        };
        const drag = new Drag(application.page, link, {x: 0, y: 0});

        assert.equal(await drag.over(fileGrid.localItem(localDirectory)), "none");
        await fixture.waitForRefusedDrop(local);
        assert.equal(await drag.over(fileGrid.remoteItem(remoteDirectory)), "none");
        await fixture.waitForRefusedDrop(remote);
        await drag.over(fileGrid.element.element(refreshButtonSelector).at(0));
        await fixture.waitForNoDropHint();
    });

    suite.test(ConnectedToServer, "a directory dragged into itself is refused", async (fixture) => {
        const {fileGrid, localHome} = fixture;
        const inner = "inner";
        fs.mkdirSync(path.join(localHome, localDirectory, inner));
        await fileGrid.showOrigin(1, "local");
        await fileGrid.item(secondLocal, localDirectory).doubleClick();
        await fileGrid.item(secondLocal, inner).waitForCount(1);
        await fileGrid.localItem(localDirectory).click();
        const drag = await fileGrid.localItem(localDirectory).startDrag();

        for (const held of [[], ["Control"]]) {
            assert.equal(await drag.over(fileGrid.item(secondLocal, inner), held), "none");
            await fileGrid.dropHint(secondLocal, refusedDrop).waitForCount(1);
        }
        await drag.over(fileGrid.element.element(refreshButtonSelector).at(0));
        await drag.drop();
    });

    suite.test(ConnectedToServer, "a listing that changes during a drag takes its hint away until the drag moves on", async (fixture) => {
        const {application, fileGrid, remoteHome} = fixture;
        await fileGrid.localItem(localFile).click();
        const drag = await fileGrid.localItem(localFile).startDrag();
        await drag.over(fileGrid.remoteItem(remoteDirectory));
        await fileGrid.dropHint(remote).waitForCount(1);
        await fileGrid.element.element(highlightedItemSelector).waitForCount(1);

        // An event that bubbled would clear the selection, as a click elsewhere does.
        await application.page.evaluate(
            `document.querySelectorAll(".nui-file-grid-side")[${remote}].querySelector(${JSON.stringify(refreshButtonSelector)})
                .dispatchEvent(new MouseEvent("click"))`,
        );
        await fixture.waitForNoDropHint();

        await drag.over(fileGrid.remoteItem(remoteDirectory));
        await fixture.waitForDropHint(remote, `Upload to ${remoteHome}/${remoteDirectory}`);
        await fileGrid.element.element(highlightedItemSelector).waitForCount(1);
        await drag.drop();
        await confirmDialog(application).press("no");
    });
});
