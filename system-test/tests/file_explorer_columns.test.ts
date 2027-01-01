import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {byTestId, confirmDialog, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, FileGrid} from "../framework/index.ts";

const fileName = "notes.txt";
const hiddenFileName = ".settings";
const directoryName = "photos";
/** Only in the directory, tells its listing from the one of the home. */
const pictureName = "picture.txt";
const copyToOtherSide = "Copy to Other Side";
const moveToOtherSide = "Move to Other Side";
const listFiles = "RpcFilesystem::listFiles";
/** What the backend answers when the directory to list does not exist. */
const goneAnswer = {success: false, error: "No such file or directory", isGone: true};
const suggestionSelector = ".nui-file-explorer-suggestions-item";
const sortButtonSelector = "button[id^='nfe-sort-']";
const cancelButtonSelector = ".opq-card .opq-cancel-main";
const canceledCardSelector = ".opq-card.opq-canceled";
const menuEntrySelector = ".script-nui-popup-menu__item";
const pathInputSelector = ".nui-file-grid-path-bar input";
const otherColumnButtonSelector = ".nui-file-grid-head-end button";
const first = 0;
const second = 1;

/** An application with a local shell open. Its file explorer lists a home with a file and a directory. */
class OpenLocalShell extends Fixture {
    application!: Application;
    fileGrid!: FileGrid;
    home!: string;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["workstation"] = {
                ...shellSession(),
                queueOptions: {startInPausedState: false},
            };
        });
        this.home = home.directory;
        fs.writeFileSync(this.inHome(fileName), "text\n");
        fs.writeFileSync(this.inHome(hiddenFileName), "hidden\n");
        fs.mkdirSync(this.inHome(directoryName));
        fs.writeFileSync(this.inHome(directoryName, pictureName), "picture\n");
        this.application = await this.startApplication({home});
        this.fileGrid = await this.connect();
    }

    /** Opens the session in one more tab, resolves with its file explorer once it lists the home. */
    async connect() {
        const fileGrid = await (await this.application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.localItem(fileName).waitForCount(1);
        return fileGrid;
    }

    /** Ends the application, starts it again on the same home and opens the session. */
    async restart(): Promise<void> {
        await this.application.stop();
        await this.application.start();
        this.fileGrid = await this.connect();
    }

    /** Renames an item of the first side with the dialog that F2 opens. */
    async rename(name: string, newName: string): Promise<void> {
        const {page} = this.application;
        await this.fileGrid.localItem(name).click();
        await page.press("F2");
        const input = page.element(`dialog[open] ${byTestId("input-dialog-input")}`);
        await input.click();
        await page.press("Control+a");
        await page.type(newName);
        await page.press("Enter");
    }

    inHome(...names: string[]): string {
        return path.join(this.home, ...names);
    }
}

/** The file explorer shows two columns: the home on the left, the directory on the right. */
class TwoDirectories extends OpenLocalShell {
    override async setup(): Promise<void> {
        await super.setup();
        await this.fileGrid.otherColumnButton(first).click();
        await this.fileGrid.secondLocalItem(directoryName).doubleClick();
        await this.fileGrid.secondLocalItem(pictureName).waitForCount(1);
    }

    /** Waits until the file is only in the directory, on the disk and in both listings. */
    async waitForMovedFile(): Promise<void> {
        await this.fileGrid.secondLocalItem(fileName).waitForCount(1);
        await this.fileGrid.localItem(fileName).waitForCount(0);
        assert.ok(!fs.existsSync(this.inHome(fileName)));
        assert.equal(fs.readFileSync(this.inHome(directoryName, fileName), "utf8"), "text\n");
    }

    /** Waits until the directory lists a copy of the file, which is still in the home. */
    async waitForCopiedFile(): Promise<void> {
        await this.fileGrid.secondLocalItem(fileName).waitForCount(1);
        assert.equal(await this.fileGrid.localItem(fileName).count(), 1);
        assert.equal(fs.readFileSync(this.inHome(fileName), "utf8"), "text\n");
        assert.equal(fs.readFileSync(this.inHome(directoryName, fileName), "utf8"), "text\n");
    }
}

new Suite("One or two columns in the file explorer").define((suite) => {
    suite.test(OpenLocalShell, "a local session starts with one column and shows a second one in the same directory", async ({fileGrid}) => {
        assert.deepEqual(await fileGrid.shownSides(), [true]);

        await fileGrid.localItem(directoryName).doubleClick();
        await fileGrid.localItem(pictureName).waitForCount(1);
        await fileGrid.otherColumnButton(first).click();

        await fileGrid.secondLocalItem(pictureName).waitForCount(1);
        assert.deepEqual(await fileGrid.shownSides(), [true, true]);
    });

    suite.test(TwoDirectories, "a column that is shown again lists its directory as it is now", async (fixture) => {
        const {fileGrid} = fixture;
        await fileGrid.otherColumnButton(first).click();
        assert.deepEqual(await fileGrid.shownSides(), [true, false]);
        fs.writeFileSync(fixture.inHome(directoryName, "later.txt"), "later\n");

        await fileGrid.otherColumnButton(first).click();

        await fileGrid.secondLocalItem("later.txt").waitForCount(1);
        await fileGrid.secondLocalItem(pictureName).waitForCount(1);
        assert.deepEqual(await fileGrid.shownSides(), [true, true]);
    });

    suite.test(TwoDirectories, "the second column can be the one that stays", async ({fileGrid}) => {
        await fileGrid.otherColumnButton(second).click();
        assert.deepEqual(await fileGrid.shownSides(), [false, true]);

        await fileGrid.otherColumnButton(second).click();

        await fileGrid.localItem(fileName).waitForCount(1);
        assert.deepEqual(await fileGrid.shownSides(), [true, true]);
    });

    suite.test(TwoDirectories, "a file is copied to the other side from the context menu", async (fixture) => {
        await fixture.fileGrid.openLocalMenu(fileName);
        await fixture.fileGrid.chooseMenuEntry(copyToOtherSide);
        await fixture.waitForCopiedFile();
    });

    suite.test(TwoDirectories, "what a copy left out is on its card, or in a notice without the queue", async (fixture) => {
        const {application, fileGrid} = fixture;
        const lockedDirectory = "locked";
        fs.mkdirSync(fixture.inHome(lockedDirectory));
        fs.writeFileSync(fixture.inHome(lockedDirectory, "readable.txt"), "text\n");
        fs.writeFileSync(fixture.inHome(lockedDirectory, "secret.txt"), "text\n", {mode: 0o000});
        await fileGrid.localItem(fileName).click();
        await application.page.press("F5");

        const isInNotice = `[...document.querySelectorAll(".snc-toast-message")].some((notice) => notice.textContent.includes("secret.txt"))`;
        await fileGrid.openLocalMenu(lockedDirectory);
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await application.page.element(".opq-card.opq-partial-success").waitForCount(1);
        fs.writeFileSync(fixture.inHome("secret.txt"), "text\n", {mode: 0o000});
        await fileGrid.localItem(fileName).click();
        await application.page.press("F5");
        await fileGrid.openLocalMenu("secret.txt");
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await application.page.element(".opq-card.opq-failed").waitForCount(1);
        await application.page.nextFrames();
        assert.equal(await application.page.evaluate(isInNotice), false);
        assert.equal(await application.page.element(".snc-toast-message").count(), 0);

        await application.page.element(".lm-TabBar-tab", "Operation Queue").element(".lm-TabBar-tabCloseIcon").click();
        await application.page.element(".opq-card").waitForCount(0);
        await fileGrid.openLocalMenu(lockedDirectory);
        await fileGrid.chooseMenuEntry(copyToOtherSide);
        await confirmDialog(application).press("yes");
        await application.page.waitFor(isInNotice, "the notice that names the file");
    });

    suite.test(TwoDirectories, "a cancelled copy says how much arrived and what failed before", async (fixture) => {
        const {application, fileGrid} = fixture;
        const source = "source";
        for (const directory of ["a", "b"])
            fs.mkdirSync(fixture.inHome(source, directory), {recursive: true});
        fs.writeFileSync(fixture.inHome(source, "a", "secret.txt"), "text\n", {mode: 0o000});
        fs.writeFileSync(fixture.inHome(source, "b", "big"), "");
        fs.truncateSync(fixture.inHome(source, "b", "big"), 16 * 1024 ** 3);
        await fileGrid.localItem(source).waitForCount(0);
        await fileGrid.localItem(directoryName).click();
        await application.page.press("F5");
        await fileGrid.localItem(source).doubleClick();
        await fileGrid.localItem("a").click();
        const {x, y} = await fileGrid.localItem("b").actionPoint("click", {});
        await application.page.clickAt(x, y, "left", ["Shift"]);

        await application.page.press("Control+c");
        await fileGrid.secondLocalItem(pictureName).click();
        await application.page.press("Control+v");
        await fileGrid.secondLocalItem("b").waitForCount(0);
        await application.page.waitFor(
            `[...document.querySelectorAll(".opq-bulk-file-row")].some((row) => row.textContent.includes("big"))`,
            "the big file to be copied",
        );
        await application.page.element(cancelButtonSelector).click();
        await confirmDialog(application).press("yes");

        const canceled = application.page.element(canceledCardSelector);
        await canceled.waitForCount(1);
        await canceled.element(".opq-error-btn", "Error!").waitForCount(1);
        const [note] = await canceled.element(".opq-note").texts();
        // The two directories, of the files none.
        assert.match(note!, /^Cancelled at \d+ %, \d of \d items arrived$/);
        assert.ok(!fs.existsSync(fixture.inHome(directoryName, "b", "big")));
    });

    suite.test(TwoDirectories, "a file is moved to the other side from the context menu", async (fixture) => {
        await fixture.fileGrid.openLocalMenu(fileName);
        await fixture.fileGrid.chooseMenuEntry(moveToOtherSide);
        await fixture.waitForMovedFile();
    });

    suite.test(TwoDirectories, "a file dropped on the other side moves there", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.localItem(fileName).click();
        assert.equal(await fileGrid.localItem(fileName).dragOnto(fileGrid.secondLocalItem(pictureName)), "move");
        await confirmDialog(application).waitForFocus("yes");
        await confirmDialog(application).press("yes");
        await fixture.waitForMovedFile();
    });

    suite.test(TwoDirectories, "a cut file pasted on the other side moves there", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.localItem(fileName).click();
        await application.page.press("Control+x");
        await fileGrid.secondLocalItem(pictureName).click();
        await application.page.press("Control+v");
        await fixture.waitForMovedFile();
    });

    suite.test(TwoDirectories, "a copied file can be pasted after its side was hidden", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.localItem(fileName).click();
        await application.page.press("Control+c");
        await fileGrid.otherColumnButton(second).click();
        await application.page.press("Control+v");
        await fixture.waitForCopiedFile();
    });

    suite.test(OpenLocalShell, "the entries for the other side are there only with two columns", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(fileName);
        const labels = await fileGrid.menuLabels();
        assert.ok(!labels.includes(copyToOtherSide) && !labels.includes(moveToOtherSide), labels.join(", "));
        await fileGrid.session.owner.page.press("Escape");

        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(fileName).waitForCount(1);
        await fileGrid.openLocalMenu(fileName);

        assert.ok((await fileGrid.menuLabels()).includes(copyToOtherSide));
        // A move would do nothing.
        assert.equal(await fileGrid.disabledMenuEntryHint(moveToOtherSide), "Both sides show the same directory.");
    });

    suite.test(OpenLocalShell, "the button of the other column works with the keyboard", async ({application, fileGrid}) => {
        await fileGrid.localItem(fileName).click();
        await application.page.evaluate(`document.querySelector(${JSON.stringify(otherColumnButtonSelector)}).focus()`);
        await application.page.press("Space");

        await fileGrid.secondLocalItem(fileName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "Enter opens the selected item after a click on a button above it", async ({application, fileGrid}) => {
        await fileGrid.localItem(directoryName).click();
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(fileName).waitForCount(1);
        await application.page.press("Enter");
        await fileGrid.localItem(pictureName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "Enter belongs to an open menu and to the items once an entry was picked", async ({application, fileGrid}) => {
        const {page} = application;
        await fileGrid.localItem(directoryName).click();
        await fileGrid.element.element(sortButtonSelector).click();
        const entry = page.element(menuEntrySelector, "Name Descending");
        await entry.waitForCount(1);
        await page.press("Enter");
        await page.nextFrames();
        assert.equal(await fileGrid.localItem(directoryName).count(), 1);

        await entry.click();
        await page.press("Enter");
        await fileGrid.localItem(pictureName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "the path bar opens a path only on an Enter pressed in it", async (fixture) => {
        const {application: {page}, fileGrid} = fixture;
        await fileGrid.element.element(pathInputSelector).click();
        await page.press("Control+a");
        await page.type(fixture.inHome(directoryName));
        await page.evaluate(`document.activeElement.dispatchEvent(new KeyboardEvent("keyup", {key: "Enter", bubbles: true}))`);
        await page.nextFrames();
        assert.equal(await fileGrid.localItem(fileName).count(), 1);

        await page.press("Enter");
        await fileGrid.localItem(pictureName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "suggestions that come after the path bar was left are not shown", async (fixture) => {
        const {application: {page}, fileGrid} = fixture;
        const pathBar = fileGrid.element.element(pathInputSelector);
        const typed = fixture.inHome(directoryName.slice(0, 3));
        const listings = await page.holdBackendCalls("RpcFilesystem::listFiles");
        await pathBar.click();
        await page.press("Control+a");
        await page.type(typed);
        await listings.waitForHeld(1);
        await fileGrid.localItem(fileName).click();
        await listings.release();
        // The answer to a later question comes after theirs.
        fs.writeFileSync(fixture.inHome("later.txt"), "text\n");
        await page.press("F5");
        await fileGrid.localItem("later.txt").waitForCount(1);
        assert.equal(await page.element(suggestionSelector).count(), 0);

        await pathBar.click();
        await page.press("End");
        await page.element(suggestionSelector).at(0).waitForCount(1);
    });

    suite.test(OpenLocalShell, "the menu key opens the menu of the selected item and Escape closes it", async ({application, fileGrid}) => {
        await fileGrid.localItem(fileName).click();
        await application.page.press("ContextMenu");
        await application.page.element(menuEntrySelector, "Rename").waitForCount(1);

        await application.page.press("Escape");

        await application.page.element(menuEntrySelector).waitForCount(0);
        assert.equal(await fileGrid.localItem(fileName).count(), 1);
    });

    suite.test(OpenLocalShell, "Tab leaves the path bar in both directions", async ({application, fileGrid}) => {
        const {page} = application;
        const pathBar = fileGrid.element.element(pathInputSelector);
        const hasFocus = `document.activeElement?.matches(${JSON.stringify(pathInputSelector)}) ?? false`;
        for (const key of ["Tab", "Shift+Tab"]) {
            await pathBar.click();
            await page.waitFor(hasFocus, "the path bar to have the focus");
            await page.press(key);
            await page.waitFor(`!(${hasFocus})`, `${key} to leave the path bar`);
        }
    });

    suite.test(OpenLocalShell, "a deleted file disappears from both columns", async ({application, fileGrid}) => {
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(fileName).waitForCount(1);
        await fileGrid.localItem(fileName).click();
        await application.page.press("Delete");
        await confirmDialog(application).press("yes");

        await fileGrid.localItem(fileName).waitForCount(0);
        await fileGrid.secondLocalItem(fileName).waitForCount(0);
    });

    suite.test(OpenLocalShell, "a renamed file has its new name in both columns", async (fixture) => {
        const {fileGrid} = fixture;
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(fileName).waitForCount(1);
        await fixture.rename(fileName, "renamed.txt");

        await fileGrid.localItem("renamed.txt").waitForCount(1);
        await fileGrid.secondLocalItem("renamed.txt").waitForCount(1);
    });

    suite.test(TwoDirectories, "a column whose directory was deleted shows the parent directory", async ({application, fileGrid}) => {
        await fileGrid.localItem(directoryName).click();
        await application.page.press("Delete");
        await confirmDialog(application).press("yes");

        await fileGrid.secondLocalItem(fileName).waitForCount(1);
        await fileGrid.secondLocalItem(directoryName).waitForCount(0);
    });

    suite.test(TwoDirectories, "a column whose directory was renamed shows the parent directory", async (fixture) => {
        await fixture.rename(directoryName, "pictures");
        await fixture.fileGrid.secondLocalItem("pictures").waitForCount(1);
    });

    suite.test(TwoDirectories, "a column whose directory was deleted while it was hidden shows the parent directory", async (fixture) => {
        const {fileGrid} = fixture;
        await fileGrid.otherColumnButton(first).click();
        fs.rmSync(fixture.inHome(directoryName), {recursive: true});

        await fileGrid.otherColumnButton(first).click();

        await fileGrid.secondLocalItem(fileName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "a favorite added on one side is on the other one too", async ({fileGrid}) => {
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(directoryName).waitForCount(1);
        await fileGrid.openLocalMenu(directoryName);
        await fileGrid.chooseMenuEntry("Add to Favorites");

        await fileGrid.favorite(first, directoryName).waitForCount(1);
        await fileGrid.favorite(second, directoryName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "a second column starts with the view and the hidden files of the first one", async ({application, fileGrid}) => {
        await fileGrid.localItem(fileName).click();
        await application.page.press("Control+h");
        await fileGrid.chooseView(first, "Tiles");

        await fileGrid.otherColumnButton(first).click();

        await fileGrid.tilesView(second).waitForCount(1);
        await fileGrid.tileName(second, hiddenFileName).waitForCount(1);
    });

    suite.test(OpenLocalShell, "each column has its own view and hidden files, also after a restart", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(fileName).click();
        await application.page.press("Control+h");
        await fileGrid.secondLocalItem(hiddenFileName).waitForCount(1);
        await fileGrid.chooseView(second, "Tiles");
        await fileGrid.tilesView(second).waitForCount(1);
        assert.equal(await fileGrid.localItem(hiddenFileName).count(), 0);
        assert.equal(await fileGrid.tilesView(first).count(), 0);

        await fixture.restart();
        await fixture.fileGrid.otherColumnButton(first).click();

        await fixture.fileGrid.tilesView(second).waitForCount(1);
        await fixture.fileGrid.tileName(second, hiddenFileName).waitForCount(1);
        assert.equal(await fixture.fileGrid.localItem(hiddenFileName).count(), 0);
        assert.equal(await fixture.fileGrid.tilesView(first).count(), 0);
    });

    suite.test(OpenLocalShell, "a view picked in the second column is also in the second column of another session", async (fixture) => {
        await fixture.fileGrid.otherColumnButton(first).click();
        await fixture.fileGrid.secondLocalItem(fileName).waitForCount(1);
        const other = await fixture.connect();
        await other.otherColumnButton(first).click();
        await other.secondLocalItem(fileName).waitForCount(1);

        await other.chooseView(second, "Tiles");

        await fixture.fileGrid.tilesView(second).waitForCount(1);
        assert.equal(await fixture.fileGrid.tilesView(first).count(), 0);
        assert.equal(await other.tilesView(first).count(), 0);
    });

    suite.test(TwoDirectories, "a file dropped from the desktop is copied to the second column it hits", async (fixture) => {
        await fixture.fileGrid.dropFromDesktop(second, fixture.inHome(fileName));
        // The question whether to move or copy, "no" copies.
        await confirmDialog(fixture.application).press("no");
        await fixture.waitForCopiedFile();
    });

    suite.test(TwoDirectories, "a column that is shown again keeps its scroll position", async (fixture) => {
        const {application, fileGrid} = fixture;
        for (let index = 0; index < 300; ++index)
            fs.writeFileSync(fixture.inHome(directoryName, `many ${index}.txt`), "");
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem("many 299.txt").waitForCount(1);
        await fileGrid.scrollTo(second, 600);
        await fileGrid.otherColumnButton(first).click();
        fs.writeFileSync(fixture.inHome(directoryName, "later.txt"), "later\n");

        await fileGrid.otherColumnButton(first).click();

        await fileGrid.secondLocalItem("later.txt").waitForCount(1);
        await application.page.nextFrames();
        assert.equal(await fileGrid.scrollPosition(second), 600);
    });

    suite.test(TwoDirectories, "a column whose directory can no longer be listed stays there and shows the error", async (fixture) => {
        const {application, fileGrid} = fixture;
        fs.chmodSync(fixture.inHome(directoryName), 0o000);
        try {
            await fixture.rename(fileName, "renamed.txt");

            await confirmDialog(application).button("ok").waitForCount(1);
            assert.ok((await confirmDialog(application).text()).includes(fixture.inHome(directoryName)));
            await confirmDialog(application).press("ok");
            assert.equal(await fileGrid.secondLocalItem(pictureName).count(), 1);
        } finally {
            fs.chmodSync(fixture.inHome(directoryName), 0o755);
        }
    });

    suite.test(TwoDirectories, "a column leaves a directory deleted between two refreshes", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await application.page.holdBackendCalls(listFiles);
        for (let shown = 0; shown < 2; ++shown) {
            await fileGrid.otherColumnButton(first).click();
            await fileGrid.otherColumnButton(first).click();
        }
        await listings.waitForHeld(2);

        await listings.answer(0, {success: true, files: []});
        await listings.answer(1, goneAnswer);

        await listings.waitForHeld(3);
        assert.equal(((await listings.heldArguments())[2][1] as {path: string}).path, fixture.home);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(OpenLocalShell, "a refresh does not hide the error of a directory the user is opening", async ({application, fileGrid}) => {
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.secondLocalItem(directoryName).waitForCount(1);
        const listings = await application.page.holdBackendCalls(listFiles);
        await fileGrid.secondLocalItem(directoryName).doubleClick();
        await fileGrid.otherColumnButton(first).click();
        await fileGrid.otherColumnButton(first).click();
        await listings.waitForHeld(2);

        await listings.answer(1, goneAnswer);

        await confirmDialog(application).button("ok").waitForCount(1);
        assert.equal((await listings.heldArguments()).length, 2);
        await fileGrid.secondLocalItem(fileName).waitForCount(1);
    });
});
