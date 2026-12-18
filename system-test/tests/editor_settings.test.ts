import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, ConfirmDialog, DocumentEditor, FileGrid, Home} from "../framework/index.ts";

const sessionName = "workstation";
const mebibyte = 1024 * 1024;
const tooLargeHeader = "Too Large for the Editor";
const fontSizeSetting = "setting-general-general-editor-fontSize";
const hexBytesPerRowSetting = "setting-general-general-editor-hexBytesPerRow";
const sizeLimitSetting = "setting-general-general-editor-sizeLimitMebibytes";
const lineEndingSetting = "setting-general-general-editor-defaultLineEnding";
/** Monaco draws the lines of the text in this element, in the font of the editor. */
const monacoLinesSelector = ".monaco-editor .view-lines";

/** An application with a local shell open, the local side of its file explorer lists the home with the test files. */
class OpenLocalShell extends Fixture {
    home!: Home;
    application!: Application;
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = shellSession();
        });
        fs.writeFileSync(this.pathOf("notes.txt"), "#!/bin/sh\necho hello\n");
        fs.writeFileSync(this.pathOf("single.txt"), "a");
        fs.writeFileSync(this.pathOf("data.bin"), Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 0x0d]));
        // Sparse: only their sizes count.
        this.writeSparse("two.bin", 2 * mebibyte);
        this.writeSparse("eleven.bin", 11 * mebibyte);

        this.application = await this.startApplication({home: this.home});
        await this.connect();
    }

    pathOf(name: string): string {
        return path.join(this.home.directory, name);
    }

    read(name: string): string {
        return fs.readFileSync(this.pathOf(name), "latin1");
    }

    writeSparse(name: string, size: number): void {
        fs.writeFileSync(this.pathOf(name), "");
        fs.truncateSync(this.pathOf(name), size);
    }

    /** Opens the session and takes its file explorer. */
    async connect(): Promise<void> {
        const session = await this.application.connect();
        const fileGrid = await session.fileGrid();
        assert.notEqual(fileGrid, null);
        this.fileGrid = fileGrid!;
    }

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openInEditor(this.home.directory, name);
        await document.waitUntilOpen();
        return document;
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    /** Opens the settings, changes them and closes them again once the change is saved. */
    async changeSettings(change: () => Promise<void>): Promise<void> {
        const {settings, sessionConfigurations} = this.application;
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await change();
        await sessionConfigurations.waitForLoads(loads + 1);
        await settings.close();
    }

    /** Opens the file and expects the too large dialog instead of a document, which it answers with No. */
    async openRefused(name: string): Promise<void> {
        const document = await this.fileGrid.openInEditor(this.home.directory, name);
        await this.dialog.waitUntilOpen();
        assert.match(await this.dialog.text(), new RegExp(tooLargeHeader));
        await this.dialog.press("no");
        assert.equal(await document.isOpen(), false);
    }
}

new Suite("Editor settings").define((suite) => {
    suite.test(OpenLocalShell, "a changed setting applies to open documents and survives a restart", async (fixture) => {
        const text = await fixture.open("notes.txt");
        const hex = await fixture.open("data.bin");
        await hex.waitForBytesPerRow(16);
        await text.element.element(monacoLinesSelector).waitForStyle("font-size", "14px");

        await fixture.changeSettings(async () => {
            await fixture.application.settings.enter(fontSizeSetting, "20");
            await fixture.application.settings.choose(hexBytesPerRowSetting, "8");
        });

        await hex.waitForBytesPerRow(8);
        await hex.hexView().waitForStyle("font-size", "20px");
        await text.show();
        await text.element.element(monacoLinesSelector).waitForStyle("font-size", "20px");
        const written = fixture.home.readConfiguration().editorOptions;
        assert.equal(written.fontSize, 20);
        assert.equal(written.hexBytesPerRow, "Eight");

        await fixture.application.restart();
        await fixture.connect();
        const reopenedText = await fixture.open("notes.txt");
        await reopenedText.element.element(monacoLinesSelector).waitForStyle("font-size", "20px");
        const reopenedHex = await fixture.open("data.bin");
        await reopenedHex.waitForBytesPerRow(8);
        await reopenedHex.hexView().waitForStyle("font-size", "20px");
    });

    suite.test(OpenLocalShell, "the default line ending decides the bytes of new lines in a file without one", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.choose(lineEndingSetting, "CRLF"));

        const document = await fixture.open("single.txt");
        await document.waitForBarText("line-ending", "CRLF");
        await document.pressInText("Control+End");
        // Monaco gives a typed line break the ending of the document.
        await document.type("\nb");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("single.txt"), "a\r\nb");

        const withLineBreaks = await fixture.open("notes.txt");
        await withLineBreaks.waitForBarText("line-ending", "LF");
    });

    suite.test(OpenLocalShell, "a size limit above 10 MiB warns that the editor gets slow, above 100 MiB that it is risky", async (fixture) => {
        const {settings} = fixture.application;
        await settings.open();
        await settings.waitForNotice(null);

        await settings.enter(sizeLimitSetting, "11");
        await settings.waitForNotice("warning");
        assert.match(await settings.noticeText(), /not made for large files/);

        await settings.enter(sizeLimitSetting, "101");
        await settings.waitForNotice("danger");
        assert.match(await settings.noticeText(), /out of memory/);

        await settings.enter(sizeLimitSetting, "100");
        await settings.waitForNotice("warning");
        await settings.enter(sizeLimitSetting, "10");
        await settings.waitForNotice(null);
    });

    suite.test(OpenLocalShell, "a lower size limit shows the too large dialog for a file the default opens", async (fixture) => {
        await (await fixture.open("two.bin")).close();

        await fixture.changeSettings(() => fixture.application.settings.enter(sizeLimitSetting, "1"));

        await fixture.openRefused("two.bin");
    });

    suite.test(OpenLocalShell, "a higher size limit opens a file the default refuses", async (fixture) => {
        await fixture.openRefused("eleven.bin");

        await fixture.changeSettings(() => fixture.application.settings.enter(sizeLimitSetting, "12"));

        const document = await fixture.open("eleven.bin");
        assert.equal(await fixture.dialog.question(), null);
        await document.close();
    });
});
