import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, shellSession, skipOnboarding, Suite, TimeoutError} from "../framework/index.ts";
import type {Application, ConfirmDialog, DocumentEditor, FileGrid, Home, PageElement, Session, Terminal} from "../framework/index.ts";

const sessionName = "workstation";
const script = "#!/bin/sh\necho hello\n";
/** Binary bytes, one character per byte: the file opens in Hex. */
const binary = "\x89PNG\r\n\x1A\n\0\0\0\rIHDR\0\0\x01\0";
const closeTab = "Control+w";
/** The close confirm's Discard is the dialog's No. */
const discardAnswer = "no";
/** Lumino renders the label of a dock tab with this class. */
const dockTabLabelSelector = ".lm-TabBar-tabLabel";
const fileExplorerTabLabel = "File Explorer";
const fileWaitMilliseconds = 5_000;
const filePollMilliseconds = 50;
const failureOutputLines = 60;

/** An application with a local shell open: a terminal, and the file explorer listing the home with the test files. */
class OpenLocalShell extends Fixture {
    home!: Home;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = shellSession();
        });
        fs.writeFileSync(this.pathOf("deploy.sh"), script);
        fs.writeFileSync(this.pathOf("data.bin"), Buffer.from(binary, "latin1"));

        this.application = await this.startApplication({home: this.home});
        this.session = await this.application.connect();
        const fileGrid = await this.session.fileGrid();
        assert.notEqual(fileGrid, null);
        this.fileGrid = fileGrid!;
    }

    pathOf(name: string): string {
        return path.join(this.home.directory, name);
    }

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openInEditor(this.home.directory, name);
        await document.waitUntilOpen();
        return document;
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    /** Clicks the label of a dock tab, which makes it the current tab of its area. */
    clickTab(label: string): Promise<void> {
        return this.application.page.element(dockTabLabelSelector, label).click();
    }

    tabCount(label: string): Promise<number> {
        return this.application.page.element(dockTabLabelSelector, label).count();
    }

    /** The only terminal of the session. */
    async terminal(): Promise<Terminal> {
        const terminals = await this.session.terminals();
        if (terminals.length !== 1)
            assert.fail(`the session has ${terminals.length} terminals instead of 1, ${await this.stateNote()}`);
        return terminals[0]!;
    }

    /** Checks that the terminal and its tab are still there. */
    async expectTerminalOpen(terminalTab: PageElement): Promise<void> {
        await this.terminal();
        const tabCount = await terminalTab.count();
        if (tabCount !== 1)
            assert.fail(`${tabCount} tabs are the terminal's instead of 1, ${await this.stateNote()}`);
    }

    /** What tells why a terminal is missing, as a part of an error message. */
    private async stateNote(): Promise<string> {
        const labels = await this.application.page.element(dockTabLabelSelector).texts();
        return `the dock tabs are ${JSON.stringify(labels)}, the application's output ends with:\n${this.application.outputTail(failureOutputLines)}`;
    }

    /** Waits until the shell wrote the file. */
    async waitForFile(name: string): Promise<void> {
        const deadline = Date.now() + fileWaitMilliseconds;
        while (!fs.existsSync(this.pathOf(name))) {
            if (Date.now() > deadline)
                throw new TimeoutError(`the shell did not write ${name}`);
            await new Promise((resolve) => setTimeout(resolve, filePollMilliseconds));
        }
    }
}

new Suite("Close tab shortcut").define((suite) => {
    suite.test(OpenLocalShell, "Ctrl+W in a focused document closes its tab", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.pressInText(closeTab);
        await document.element.waitForCount(0);
        assert.equal(await fixture.dialog.question(), null);
    });

    suite.test(OpenLocalShell, "Ctrl+W in a focused Hex view closes its tab", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForMode("hex");
        await document.pressHexByte(0);
        await document.press(closeTab);
        await document.element.waitForCount(0);
    });

    suite.test(OpenLocalShell, "Ctrl+W on unsaved text asks first, Cancel keeps the tab and Discard closes it", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await document.press(closeTab);
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /Save Changes to 'deploy\.sh'\?/);
        await fixture.dialog.press("cancel");
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);

        await document.pressInText(closeTab);
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(discardAnswer);
        await document.element.waitForCount(0);
        assert.equal(fs.readFileSync(fixture.pathOf("deploy.sh"), "utf8"), script);
    });

    suite.test(OpenLocalShell, "Ctrl+W with the file explorer current closes it", async (fixture) => {
        await fixture.clickTab(fileExplorerTabLabel);
        await fixture.application.page.press(closeTab);
        await fixture.fileGrid.element.waitForCount(0);
        assert.equal(await fixture.tabCount(fileExplorerTabLabel), 0);
    });

    suite.test(OpenLocalShell, "Ctrl+W typed into a focused terminal goes to the shell and closes no tab", async (fixture) => {
        const terminal = await fixture.terminal();
        const terminalTab = await terminal.tab();
        await terminal.element.click();
        // Ctrl+W deletes the word before the cursor: the file stays because rm loses its operand.
        await fixture.application.page.insertText(`echo kept > ${fixture.pathOf("word.txt")}; rm ${fixture.pathOf("word.txt")}`);
        // A press on a tab leaves the focus in the terminal, typing there makes it the area worked in again.
        await fixture.clickTab(fileExplorerTabLabel);
        await fixture.application.page.press("End");
        await fixture.application.page.press(closeTab);
        await fixture.application.page.press("Enter");
        await fixture.waitForFile("word.txt");
        assert.equal(fs.readFileSync(fixture.pathOf("word.txt"), "utf8"), "kept\n");
        await fixture.expectTerminalOpen(terminalTab);
        assert.equal(await fixture.fileGrid.element.count(), 1);
    });

    suite.test(OpenLocalShell, "Ctrl+W with a terminal current but not focused leaves it open", async (fixture) => {
        const terminal = await fixture.terminal();
        const terminalTab = await terminal.tab();
        await fixture.fileGrid.element.element("input").at(0).click();
        await terminalTab.click();
        await fixture.application.page.press(closeTab);
        await fixture.clickTab(fileExplorerTabLabel);
        await fixture.application.page.press(closeTab);
        await fixture.fileGrid.element.waitForCount(0);
        await fixture.expectTerminalOpen(terminalTab);
    });
});
