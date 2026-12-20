import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, defaultLayout, documentEditors, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, ConfirmDialog, DocumentEditor, FileGrid, HexRow, Home} from "../framework/index.ts";

const sessionName = "workstation";
const script = "#!/bin/sh\necho hello\n";
/** The languages the language menu lists before "More languages...", in its order. */
const commonLanguages = ["plaintext", "shell", "powershell", "json", "yaml", "ini", "python", "bat", "javascript"];
const pythonScript = "#!/usr/bin/env python3\nprint('hello')\n";
/** U+2028 and U+2029, which Monaco offers to remove unless told not to. */
const unusualTerminators = "a b c\n";
/** Mixed line endings, a lone CR and a byte that is not UTF-8 (a Latin-1 "é"): the file opens in Raw text. */
const legacyIni = "[core]\r\nname = Caf\xE9\nretries = 3\rend";
/** Two lines ending in CRLF among four ending in LF. */
const mixedEndings = "one\r\ntwo\r\nthree\nfour\nfive\nsix\n";
/** Three lines ending in a lone CR, each before a line of one letter. */
const loneCrs = "a\rb\nc\rd\ne\rf\n";
/** Binary bytes, one character per byte: NULs, control bytes, line breaks, bytes from 0x80 and markup characters. */
const binary = "\x89PNG\r\n\x1A\n\0\0\0\rIHDR\0\0\x01\0\0\0\x01\0\x08\x06\0\0\0\x1F\x15\xC4\x89<&>\x7Fend!";
/** A UTF-8 byte order mark, one character per byte. */
const byteOrderMark = "\xEF\xBB\xBF";
/** Monaco merges the edits of a replace all with this many matches into one change. */
const mergedMatchCount = 1_200;
/** The longest language name Monaco knows: "FreeMarker2 (Bracket/Bracket)". */
const longLanguage = "freemarker2.tag-bracket.interpolation-bracket";
/** Thousands of each line ending and a byte that is no UTF-8: it opens in Raw text. */
const longEndings = `${"x\n".repeat(9_893)}${"y\r\n".repeat(1_100)}${"z\r".repeat(7)}Caf\xE9\n`;
/** CRLF on every third line, LF on the others, and one "item" per line. */
const manyItems = Array.from({length: mergedMatchCount}, (_, index) => `item ${index}${index % 3 === 0 ? "\r\n" : "\n"}`).join("");
/** One byte more than the editor opens. */
const tooLargeSize = 10 * 1024 * 1024 + 1;
const tooLargeHeader = "Too Large for the Editor";
/** How long the header shows a successful save. */
const saveMomentMilliseconds = 4_000;
/** The close confirm's Save and Discard are the dialog's Yes and No. */
const saveAnswer = "yes";
const discardAnswer = "no";

/** The bytes, one per character, as Copy gives them from the hex pane: "23 21 2F". */
function hexOf(bytes: string): string {
    return [...bytes].map((char) => char.charCodeAt(0).toString(16).toUpperCase().padStart(2, "0")).join(" ");
}

/** The rows the Hex view shows of the bytes, one character per byte, at perRow bytes per row. */
function hexRows(bytes: string, perRow: number): HexRow[] {
    const rows: HexRow[] = [];
    for (let start = 0; start < bytes.length; start += perRow) {
        const row = [...bytes.slice(start, start + perRow)];
        const digits = (char: string, index: number) =>
            (index > 0 && index % 8 === 0 ? " " : "") + char.charCodeAt(0).toString(16).toUpperCase().padStart(2, "0");
        const shown = (char: string) => (char.charCodeAt(0) >= 0x20 && char.charCodeAt(0) < 0x7f ? char : ".");
        rows.push({
            offset: start.toString(16).toUpperCase().padStart(8, "0"),
            hex: row.map(digits).join(" "),
            ascii: row.map(shown).join(""),
        });
    }
    return rows;
}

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
        this.write("deploy.sh", script);
        this.write("notes.txt", script);
        this.write("run", pythonScript);
        this.write("readme", "no hints here\n");
        this.write("draft", "");
        this.write("separators.txt", unusualTerminators);
        this.writeBytes("legacy.ini", legacyIni);
        this.writeBytes("long-endings.ini", longEndings);
        this.write("long.txt", "line\n".repeat(12_000));
        this.writeBytes("items.txt", manyItems);
        this.writeBytes("lone-crs.txt", loneCrs);
        this.writeBytes("mixed.txt", mixedEndings);
        this.writeBytes("data.bin", binary);
        this.writeBytes("bom.txt", `${byteOrderMark}hello\n`);
        this.write("locked.txt", script);
        fs.chmodSync(this.pathOf("locked.txt"), 0o444);
        // Sparse: only its size counts.
        fs.writeFileSync(this.pathOf("big.txt"), "");
        fs.truncateSync(this.pathOf("big.txt"), tooLargeSize);

        this.application = await this.startApplication({home: this.home});
        const session = await this.application.connect();
        const fileGrid = await session.fileGrid();
        assert.notEqual(fileGrid, null);
        this.fileGrid = fileGrid!;
    }

    pathOf(name: string): string {
        return path.join(this.home.directory, name);
    }

    write(name: string, content: string): void {
        fs.writeFileSync(this.pathOf(name), content);
    }

    read(name: string): string {
        return fs.readFileSync(this.pathOf(name), "utf8");
    }

    /** Writes the bytes of content, one per character (Latin-1). */
    writeBytes(name: string, content: string): void {
        fs.writeFileSync(this.pathOf(name), Buffer.from(content, "latin1"));
    }

    /** The bytes of the file, one character each (Latin-1). */
    readBytes(name: string): string {
        return fs.readFileSync(this.pathOf(name)).toString("latin1");
    }

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openInEditor(this.home.directory, name);
        await document.waitUntilOpen();
        return document;
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    /** Clicks the × of the document's tab and waits for the confirm, resolving its text. */
    async requestCloseAndConfirm(document: DocumentEditor): Promise<string> {
        await document.requestClose();
        await this.dialog.waitUntilOpen();
        return this.dialog.text();
    }

    /** Saves into a conflict and waits for the banner. */
    async saveIntoConflict(document: DocumentEditor): Promise<void> {
        await document.pressSave();
        await document.waitForSaveConflict();
    }

    /** Opens a file, types into it and changes the file on disk, so the next save meets a conflict. */
    async conflicting(name: string, typed: string, onDisk: string): Promise<DocumentEditor> {
        const document = await this.open(name);
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        this.write(name, onDisk);
        return document;
    }
}

new Suite("Editor").define((suite) => {
    suite.test(OpenLocalShell, "a local file opens from the context menu, takes typing and saves with Ctrl+S", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        assert.equal(await document.isDirty(), false);

        await document.typeAtEnd("# saved");
        await document.waitForDirty(true);
        assert.equal(await document.tabIsDirty(), true);

        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await document.tabIsDirty(), false);
        assert.equal(fixture.read("deploy.sh"), `${script}# saved`);
    });

    suite.test(OpenLocalShell, "Save as writes a plain text document to a new file, which it shows and saves to from then on", async (fixture) => {
        const dialogs = await fixture.application.page.holdBackendCalls("Nui::showSaveDialog");
        const document = await fixture.open("draft");
        await document.waitForEditorLanguage("plaintext");
        await document.typeAtEnd("#!/bin/sh\necho hi\n");
        await document.waitForDirty(true);

        await document.pressSaveAs();
        await dialogs.waitForHeld(1);
        const [[options]] = await dialogs.heldArguments();
        assert.equal((options as {defaultPath: string}).defaultPath, fixture.pathOf("draft"));
        await dialogs.answer(0, fixture.pathOf("deploy-new.sh"));

        const saved = document.movedTo(fixture.pathOf("deploy-new.sh"));
        await saved.waitUntilOpen();
        await saved.waitForDirty(false);
        assert.equal(fixture.read("deploy-new.sh"), "#!/bin/sh\necho hi\n");
        assert.equal(fixture.read("draft"), "", "the old file stays as it was");
        await saved.waitForEditorLanguage("shell");
        await fixture.fileGrid.localItem("deploy-new.sh").waitForCount(1);
        assert.equal(await saved.shownPath(), fixture.pathOf("deploy-new.sh"));
        await saved.tab().waitForCount(1);
        assert.equal(await document.tab().exists(), false, "no tab names the old file");

        await saved.typeAtEnd("echo again\n");
        await saved.pressSave();
        await saved.waitForDirty(false);
        assert.equal(fixture.read("deploy-new.sh"), "#!/bin/sh\necho hi\necho again\n");
        assert.equal(fixture.read("draft"), "");
    });

    suite.test(OpenLocalShell, "Save as from the menu keeps Python over a file the dialog agreed to replace", async (fixture) => {
        const dialogs = await fixture.application.page.holdBackendCalls("Nui::showSaveDialog");
        const document = await fixture.open("run");
        await document.waitForEditorLanguage("python");

        await document.openSaveMenu();
        assert.match((await document.element.byTestId("document-save-as").texts()).join(" "), /Ctrl\+Shift\+S/);
        await document.element.byTestId("document-save-as").click();
        await dialogs.waitForHeld(1);
        assert.ok(
            JSON.stringify(await dialogs.heldArguments()).includes(JSON.stringify({defaultPath: fixture.pathOf("run")}).slice(1, -1)),
            "the dialog starts at the document's file",
        );
        await dialogs.answer(0, fixture.pathOf("notes.txt"));

        const saved = document.movedTo(fixture.pathOf("notes.txt"));
        await saved.waitUntilOpen();
        assert.equal(fixture.read("notes.txt"), pythonScript);
        assert.equal(fixture.read("run"), pythonScript);
        await saved.waitForEditorLanguage("python");
    });

    suite.test(OpenLocalShell, "Save as onto a file open in another tab tells so, the file keeps its one tab", async (fixture) => {
        const dialogs = await fixture.application.page.holdBackendCalls("Nui::showSaveDialog");
        const before = fixture.read("notes.txt");
        const notes = await fixture.open("notes.txt");
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await document.pressSaveAs();
        await dialogs.waitForHeld(1);
        await dialogs.answer(0, fixture.pathOf("notes.txt"));

        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /'notes\.txt' is open in another editor tab/);
        await fixture.dialog.press("ok");
        assert.equal(await document.shownPath(), fixture.pathOf("deploy.sh"));
        assert.equal(await document.isDirty(), true);
        assert.equal(fixture.read("notes.txt"), before);
        await notes.tab().waitForCount(1);
    });

    suite.test(OpenLocalShell, "Save as onto a folder tells why and keeps the document, a cancelled dialog changes nothing", async (fixture) => {
        const dialogs = await fixture.application.page.holdBackendCalls("Nui::showSaveDialog");
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await document.pressSaveAs();
        await dialogs.waitForHeld(1);
        await dialogs.answer(0, null);
        await document.chooseSaveAs();
        await dialogs.waitForHeld(2);
        await dialogs.answer(1, fixture.home.directory);

        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /Could Not Save As/);
        assert.match(await fixture.dialog.text(), /Something other than a file is at that path/);
        await fixture.dialog.press("ok");
        assert.equal(await document.isDirty(), true);
        assert.equal(await document.shownPath(), fixture.pathOf("deploy.sh"));
        assert.equal(fixture.read("deploy.sh"), script);
    });

    suite.test(OpenLocalShell, "Ctrl+Shift+S in Hex starts Save as, a read-only document and a binary file offer none", async (fixture) => {
        const dialogs = await fixture.application.page.holdBackendCalls("Nui::showSaveDialog");
        const locked = await fixture.open("locked.txt");
        assert.equal(await locked.isReadOnly(), true);
        assert.equal(await locked.element.byTestId("document-save-more").exists(), false);
        await locked.pressInText("Control+Shift+S");

        const binaryDocument = await fixture.open("data.bin");
        await binaryDocument.waitForMode("hex");
        await binaryDocument.clickHexByte(0);
        await binaryDocument.waitForHexFocused();
        assert.notEqual(await binaryDocument.element.byTestId("document-save-more").attribute("disabled"), null);
        await binaryDocument.pressSaveAs();

        const document = await fixture.open("deploy.sh");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexFocused();
        await document.pressSaveAs();
        await dialogs.waitForHeld(1);
        // The presses of the read-only document and the binary file came first: the one call is the Hex view's.
        const held = await dialogs.heldArguments();
        assert.equal(held.length, 1);
        assert.equal((held[0][0] as {defaultPath: string}).defaultPath, fixture.pathOf("deploy.sh"));
    });

    suite.test(OpenLocalShell, "documents open as tabs after the terminal's, in front", async (fixture) => {
        // The terminal of a local shell is titled after the shell: its area is the one without the File Explorer.
        const deploy = await fixture.open("deploy.sh");
        const deployArea = await deploy.tabAreaLabels();
        assert.equal(deployArea.length, 2);
        assert.equal(deployArea[1], "deploy.sh");
        assert.equal(deployArea.includes("File Explorer"), false);
        const notes = await fixture.open("notes.txt");
        assert.deepEqual((await notes.tabAreaLabels()).slice(1), ["deploy.sh", "notes.txt"]);
        assert.match((await notes.tab().attribute("class")) ?? "", /lm-mod-current/);
    });

    suite.test(OpenLocalShell, "Ctrl+S saves the document it is pressed in, also after another one closed", async (fixture) => {
        const deploy = await fixture.open("deploy.sh");
        const notes = await fixture.open("notes.txt");

        await deploy.show();
        await deploy.typeAtEnd("# first");
        await deploy.pressSave();
        await deploy.waitForDirty(false);
        assert.equal(fixture.read("deploy.sh"), `${script}# first`);
        assert.equal(fixture.read("notes.txt"), script);

        await notes.close();
        await deploy.typeAtEnd(" and second");
        await deploy.pressSave();
        await deploy.waitForDirty(false);
        assert.equal(fixture.read("deploy.sh"), `${script}# first and second`);
    });

    suite.test(OpenLocalShell, "closing a tab with unsaved text asks first, Cancel keeps it and Discard drops it", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        assert.match(await fixture.requestCloseAndConfirm(document), /Save Changes to 'deploy\.sh'\?/);
        await fixture.dialog.press("cancel");
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);

        await fixture.requestCloseAndConfirm(document);
        await fixture.dialog.press(discardAnswer);
        await document.element.waitForCount(0);
        assert.equal(fixture.read("deploy.sh"), script);
    });

    suite.test(OpenLocalShell, "Save in the close confirm saves, then the tab closes", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await fixture.requestCloseAndConfirm(document);
        await fixture.dialog.press(saveAnswer);
        await document.element.waitForCount(0);
        assert.equal(fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(OpenLocalShell, "a save conflict in the close confirm keeps the tab with its banner", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");

        await fixture.requestCloseAndConfirm(document);
        await fixture.dialog.press(saveAnswer);
        await document.waitForSaveConflict();
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");
    });

    suite.test(OpenLocalShell, "a file changed on disk shows the conflict on save, Overwrite writes the editor's text", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");

        await fixture.saveIntoConflict(document);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");

        await document.overwrite();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(OpenLocalShell, "the conflict banner outlasts an undo back to the saved text", async (fixture) => {
        // One word: Monaco makes one undo step of it.
        const document = await fixture.conflicting("deploy.sh", "typed", "changed on disk\n");
        await fixture.saveIntoConflict(document);

        await fixture.application.page.press("Control+Z");
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), true);
    });

    suite.test(OpenLocalShell, "Reload after a save conflict replaces the text with the file's", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");
        await fixture.saveIntoConflict(document);

        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");

        await document.typeAtEnd("# after the reload");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n# after the reload");
    });

    suite.test(OpenLocalShell, "Reload takes the file's line ending and byte order mark", async (fixture) => {
        const onDisk = "\uFEFFa\r\nb\r\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onDisk);
        await fixture.saveIntoConflict(document);
        await document.reload();
        await document.waitForDirty(false);

        // The lines it read keep CRLF in what is saved, so the model took the file's ending.
        await document.typeAtEnd("c");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("deploy.sh"), `${onDisk}c`);
    });

    suite.test(OpenLocalShell, "a reload the editor refuses keeps the conflict for the next save", async (fixture) => {
        // Mixed line endings open as Raw text, which a Text document cannot take.
        const onDisk = "a\r\nb\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onDisk);
        await fixture.saveIntoConflict(document);

        await document.reload();
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /Could Not Reload 'deploy\.sh'/);
        assert.match(await fixture.dialog.text(), /no longer plain text/);
        await fixture.dialog.press("ok");
        assert.equal(await document.hasSaveConflict(), true);

        await document.typeAtEnd(" more");
        await document.pressSaveAndWait();
        assert.equal(await document.hasSaveConflict(), true);
        assert.equal(await document.isDirty(), true);
        assert.equal(fixture.read("deploy.sh"), onDisk);
    });

    suite.test(OpenLocalShell, "a reload of a file grown too large tells why and keeps the text", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");
        await fixture.saveIntoConflict(document);
        fs.truncateSync(fixture.pathOf("deploy.sh"), tooLargeSize);

        await document.reload();
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), new RegExp(`now ${tooLargeSize} bytes`));
        await fixture.dialog.press("ok");
        assert.equal(await document.hasSaveConflict(), true);
        assert.equal(await document.isDirty(), true);
    });

    suite.test(OpenLocalShell, "Escape in the close confirm keeps the tab and its text", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await fixture.requestCloseAndConfirm(document);
        await fixture.application.page.press("Escape");
        await fixture.dialog.waitUntilClosed();
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);
    });

    suite.test(OpenLocalShell, "a saved layout leaves the open documents out", async (fixture) => {
        const {layouts, sessions} = fixture.application;
        await fixture.open("deploy.sh");

        await layouts.save("with a document");
        const saved = JSON.stringify(fixture.home.readConfiguration().sessionLayouts.shell["with a document"]);
        assert.doesNotMatch(saved, /document:/);
        assert.match(saved, /file-explorer/);

        await (await sessions.list())[0].end();
        await layouts.select("with a document");
        const session = await fixture.application.connect();
        assert.notEqual(await session.fileGrid(), null);
        assert.equal(await documentEditors(fixture.application).count(), 0);
        await layouts.select(defaultLayout);
    });

    suite.test(OpenLocalShell, "a file over the size limit offers to open it externally instead", async (fixture) => {
        const document = await fixture.fileGrid.openInEditor(fixture.home.directory, "big.txt");
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), new RegExp(tooLargeHeader));

        await fixture.dialog.press("no");
        assert.equal(await document.isOpen(), false);
    });

    suite.test(OpenLocalShell, "a write-protected file opens read-only and takes no typing", async (fixture) => {
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.saveButton().exists(), false);
        await document.waitForBarText("line-ending", "LF");
        assert.equal(await document.barItemHasMenu("line-ending"), false);
        assert.equal(await document.barItemHasMenu("encoding"), false);
        // The language changes no bytes.
        await document.chooseLanguage("ini");
        await document.waitForEditorLanguage("ini");

        await document.typeAtEnd("# typed");
        await document.pressSave();
        assert.equal(await document.isDirty(), false);
        assert.equal(fixture.read("locked.txt"), script);
    });

    suite.test(OpenLocalShell, "the line ending menu switches every line, an undo switches back", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.waitForBarText("line-ending", "LF");

        await document.chooseLineEnding("crlf");
        await document.waitForBarText("line-ending", "CRLF");
        await document.waitForDirty(true);

        await fixture.application.page.press("Control+Z");
        await document.waitForBarText("line-ending", "LF");
        await document.waitForDirty(false);

        await document.chooseLineEnding("crlf");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("notes.txt"), script.replaceAll("\n", "\r\n"));
        assert.match(await document.waitForSaved(), /^Saved \d\d:\d\d$/);
    });

    suite.test(OpenLocalShell, "Reload after a saved BOM and a line ending switch takes the file's, clean", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.chooseEncoding(true);
        await document.pressSave();
        await document.waitForDirty(false);
        await document.chooseLineEnding("crlf");
        await document.waitForDirty(true);
        fixture.write("notes.txt", "changed on disk\n");

        await fixture.saveIntoConflict(document);
        await document.reload();
        await document.waitForBarText("line-ending", "LF");
        await document.waitForBarText("encoding", "UTF-8");
        await document.waitForDirty(false);
    });

    suite.test(OpenLocalShell, "the header shows a save for a moment, a later save for a moment of its own", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.typeAtEnd("a");
        await document.pressSave();
        await document.waitForSaved();
        const firstShown = Date.now();

        // The scenario: a second save while the first one is still shown.
        await new Promise((resolve) => setTimeout(resolve, saveMomentMilliseconds / 2));
        await document.typeAtEnd("b");
        await document.pressSave();
        await document.waitForDirty(false);
        await document.waitForSaved();

        await document.waitForNoSaveState({timeoutMilliseconds: 2 * saveMomentMilliseconds});
        // The first save's moment ended while the second one was shown: the header kept showing it.
        assert.ok(Date.now() - firstShown >= saveMomentMilliseconds * 1.25);
    });

    suite.test(OpenLocalShell, "the encoding menu adds and drops the byte order mark", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.waitForBarText("encoding", "UTF-8");

        await document.chooseEncoding(true);
        await document.waitForBarText("encoding", "UTF-8 with BOM");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("notes.txt"), `\uFEFF${script}`);

        await document.chooseEncoding(false);
        await document.waitForDirty(true);
        await document.chooseEncoding(true);
        await document.waitForDirty(false);

        // The path's tooltip tells what a narrow bar hides.
        await document.chooseLineEnding("crlf");
        await document.pressSave();
        await document.waitForDirty(false);
        const saved = `﻿${script.replaceAll("\n", "\r\n")}`;
        assert.equal(fixture.read("notes.txt"), saved);
        await document.element.byTestId("document-path").waitForAttribute(
            "title",
            `${fixture.pathOf("notes.txt")}\nUTF-8 with BOM · CRLF · Plain text · ${Buffer.byteLength(saved)} bytes on disk`,
        );
    });

    suite.test(OpenLocalShell, "the cursor item follows the cursor", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.waitForBarText("cursor", "Ln 1, Col 1");

        await document.typeAtEnd("ab");
        await document.waitForBarText("cursor", "Ln 3, Col 3");
    });

    suite.test(OpenLocalShell, "Find opens Monaco's find widget, the button follows it, also for Ctrl+F", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.waitForFind(false);

        await document.find();
        await document.waitForFind(true);
        await fixture.application.page.press("Escape");
        await document.waitForFind(false);

        await fixture.application.page.press("Control+F");
        await document.waitForFind(true);
    });

    suite.test(OpenLocalShell, "the tab shows that a save is under way", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.typeAtEnd("a");
        await document.recordTabSaving();

        await document.pressSave();
        await document.waitForDirty(false);
        await document.waitForTabSaving(false);
        assert.equal(await document.tabWasSaving(), true);
    });

    suite.test(OpenLocalShell, "a file's language comes from its name or its shebang, plain text without either", async (fixture) => {
        const shell = await fixture.open("deploy.sh");
        await shell.waitForBarText("language", "Shell");
        await shell.waitForEditorLanguage("shell");
        assert.match((await shell.pathTooltip()) ?? "", /\nUTF-8 · LF · Shell · 21 bytes on disk$/);

        const python = await fixture.open("run");
        await python.waitForBarText("language", "Python");
        await python.waitForEditorLanguage("python");

        const notes = await fixture.open("notes.txt");
        await notes.waitForBarText("language", "Plain text");
        await notes.waitForEditorLanguage("plaintext");

        const readme = await fixture.open("readme");
        await readme.waitForBarText("language", "Plain text");
    });

    suite.test(OpenLocalShell, "the language menu lists the common languages, a choice changes no bytes", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.barItem("language").click();
        await document.waitForLanguageMenu(true);
        assert.deepEqual(await document.listedLanguages(), commonLanguages);

        await document.element.byTestId("document-language-powershell").click();
        await document.waitForBarText("language", "PowerShell");
        await document.waitForEditorLanguage("powershell");
        assert.match((await document.pathTooltip()) ?? "", / · PowerShell · /);
        assert.equal(await document.isDirty(), false);
    });

    suite.test(OpenLocalShell, "a narrow bar folds the encoding and the language into its overflow menu, which opens theirs", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.barItem("bar-overflow").waitForStyle("display", "none");

        // The encoding goes first, the language stays while it fits; the menu lists only what is folded.
        await document.resizeTo(420);
        await document.barItem("encoding").waitForStyle("display", "none");
        await document.barItem("bar-overflow").waitForStyle("display", "flex");
        await document.barItem("language").waitForStyle("display", "block");
        assert.equal(await document.barFits(), true);
        await document.barItem("bar-overflow").click();
        await document.element.byTestId("document-encoding-folded").waitForStyle("display", "flex");
        await document.element.byTestId("document-language-folded").waitForStyle("display", "none");
        await fixture.application.page.press("Escape");

        await document.resizeTo(380);
        await document.barItem("language").waitForStyle("display", "none");
        await document.barItem("cursor").waitForStyle("display", "block");
        assert.equal(await document.barFits(), true);

        await document.openFolded("language");
        await document.waitForMenuAt("document-language-menu", "bar-overflow");
        await document.element.byTestId("document-language-python").click();
        await document.waitForLanguageMenu(false);
        await document.waitForBarText("language", "Python");
        await document.waitForEditorLanguage("python");

        await document.openFolded("encoding");
        await document.waitForMenuAt("document-encoding-menu", "bar-overflow");
        await document.element.byTestId("document-encoding-utf8-bom").click();
        await document.waitForBarText("encoding", "UTF-8 with BOM");
        await document.waitForDirty(true);
    });

    suite.test(OpenLocalShell, "a long line number and a long language name shrink, the overflow menu stays in the bar", async (fixture) => {
        const document = await fixture.open("long.txt");
        await document.pressInText("Control+End");
        await document.waitForBarText("cursor", "Ln 12001, Col 1");
        await document.openAllLanguages();
        await document.element.byTestId(`document-language-${longLanguage}`).click();
        await document.waitForEditorLanguage(longLanguage);

        for (const width of [700, 440, 420, 400, 340, 300]) {
            await document.resizeTo(width);
            assert.equal(await document.barFits(), true, `the bar fits at ${width} px`);
        }
        await document.openFolded("language");
        await document.waitForMenuAt("document-language-menu", "bar-overflow");
    });

    suite.test(OpenLocalShell, "the overflow menu of a read-only document shows the encoding and opens the language menu", async (fixture) => {
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        await document.resizeTo(380);
        await document.barItem("language").waitForStyle("display", "none");
        assert.equal(await document.barFits(), true);

        await document.barItem("bar-overflow").click();
        assert.match((await document.element.byTestId("document-encoding-folded").texts())[0] ?? "", /UTF-8/);
        await document.element.byTestId("document-language-folded").click();
        await document.waitForMenuAt("document-language-menu", "bar-overflow");
    });

    suite.test(OpenLocalShell, "the overflow menu works by keyboard, a row opens its menu with the focus on the checked choice", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.resizeTo(380);
        await document.barItem("bar-overflow").waitForStyle("display", "flex");
        await document.focusBarItem("bar-overflow");
        await document.waitForFocusOn("document-bar-overflow");

        const page = fixture.application.page;
        await page.press("Space");
        await document.waitForBarMenu("document-bar-overflow-menu", true);
        await page.press("Tab");
        await page.press("Tab");
        await document.waitForFocusOn("document-language-folded");
        await page.press("Space");
        await document.waitForLanguageMenu(true);
        await document.waitForFocusOn("document-language-plaintext");
        await page.press("Escape");
        await document.waitForLanguageMenu(false);
    });

    suite.test(OpenLocalShell, "switching to Raw text in a narrow tab folds its wider bar, switching back unfolds it", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.resizeTo(460);
        await document.barItem("bar-overflow").waitForStyle("display", "none");

        await document.switchMode("raw");
        await document.barItem("encoding").waitForStyle("display", "none");
        await document.barItem("language").waitForStyle("display", "none");
        await document.barItem("bar-overflow").waitForStyle("display", "flex");
        assert.equal(await document.barFits(), true);

        await document.switchMode("text");
        await document.barItem("bar-overflow").waitForStyle("display", "none");
        await document.barItem("language").waitForStyle("display", "block");
    });

    suite.test(OpenLocalShell, "an open overflow menu closes once the bar widens and folds nothing", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.resizeTo(380);
        await document.barItem("bar-overflow").click();
        await document.waitForBarMenu("document-bar-overflow-menu", true);

        // A wider view without a click, which would close the menu by itself.
        await document.setViewWidth(700);
        await document.barItem("bar-overflow").waitForStyle("display", "none");
        await document.waitForBarMenu("document-bar-overflow-menu", false);
    });

    suite.test(OpenLocalShell, "More languages lists all of them, the filter narrows them, Enter takes the first", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.openAllLanguages();
        await document.waitForLanguageListed("rust", true);
        // Without a filter Enter takes nothing.
        await fixture.application.page.press("Enter");
        await document.waitForLanguageMenu(true);
        await document.waitForBarText("language", "Shell");

        await fixture.application.page.insertText("RUS");
        await document.waitForLanguageListed("json", false);
        await document.waitForEnterTarget("rust", "Enter: Rust");
        await fixture.application.page.press("Enter");
        await document.waitForLanguageMenu(false);
        await document.waitForBarText("language", "Rust");
        await document.waitForEditorLanguage("rust");

        // Reopened, the menu lists the common languages and the shown one, and all of them again without a filter.
        await document.barItem("language").click();
        await document.waitForLanguageMenu(true);
        assert.deepEqual(await document.listedLanguages(), [...commonLanguages, "rust"]);
        await document.element.byTestId("document-language-more").click();
        await document.waitForLanguageListed("json", true);
        await document.waitForLanguageListed("go", true);
    });

    suite.test(OpenLocalShell, "a file with U+2028 and U+2029 opens without a prompt and saves byte for byte", async (fixture) => {
        const document = await fixture.open("separators.txt");

        await document.typeAtEnd("d");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("separators.txt"), `${unusualTerminators}d`);
        assert.equal(await fixture.dialog.element.count(), 0);
    });

    suite.test(OpenLocalShell, "a file with mixed endings, a lone CR and a Latin-1 byte keeps every byte nobody edited", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        assert.equal(await document.mode(), "raw");

        await document.typeAtEnd("!\nmore");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        // The new line break takes the file's most frequent ending: one each of LF, CRLF and CR, LF wins the tie.
        assert.equal(fixture.readBytes("legacy.ini"), `${legacyIni}!\nmore`);
    });

    suite.test(OpenLocalShell, "Raw text marks endings other than the one for new lines and the escaped bytes", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // LF is the ending for new lines: the CRLF and the lone CR are marked, and the Latin-1 byte.
        await document.waitForMarkers(["1:CRLF", "3:CR"], ["2:E9"]);
        await document.waitForEscapeHover(2, "Byte 0xE9, not valid UTF-8. Saved unchanged.");
        await document.waitForEndingHover(3, "Lone CR (0x0D)");
        await document.waitForEndingHover(1, "CRLF, differs from the ending for new lines LF");
        await document.chooseNewLineEnding("crlf");
        await document.waitForMarkers(["2:LF", "3:CR"], ["2:E9"]);
    });

    suite.test(OpenLocalShell, "Raw text markers follow undo and redo to their lines", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // A new first line moves every other line down by one.
        await document.pressInText("Control+Home");
        await document.type("\n");
        await document.waitForMarkers(["2:CRLF", "4:CR"], ["3:E9"]);
        await document.press("Control+Z");
        await document.waitForMarkers(["1:CRLF", "3:CR"], ["2:E9"]);
        await document.press("Control+Y");
        await document.waitForMarkers(["2:CRLF", "4:CR"], ["3:E9"]);
    });

    suite.test(OpenLocalShell, "typing on both sides of an escaped byte keeps its box and its byte", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // After and before the 0xE9 at the end of line 2.
        await document.pressInText("Control+Home");
        await document.press("ArrowDown");
        await document.press("End");
        await document.type("x");
        await document.press("ArrowLeft");
        await document.press("ArrowLeft");
        await document.type("y");
        await document.waitForMarkers(["1:CRLF", "3:CR"], ["2:E9"]);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), legacyIni.replace("\xE9", "y\xE9x"));
    });

    suite.test(OpenLocalShell, "a read-only Raw text file shows its counts without a menu", async (fixture) => {
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o644);
        fixture.writeBytes("locked.txt", legacyIni);
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o444);
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.mode(), "raw");

        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1 · CR 1");
        assert.equal(await document.barItemHasMenu("new-line-ending"), false);
    });

    suite.test(OpenLocalShell, "a narrow Raw text tab hides the escaped count, the counts stay", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        await document.waitForBarText("escaped", "1 escaped");

        await document.makeNarrow();
        await document.barItem("escaped").waitForStyle("display", "none");
        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1 · CR 1");
    });

    suite.test(OpenLocalShell, "a narrow Raw text bar folds its items earlier, they fit beside the counts", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1 · CR 1");

        const shown = {encoding: "flex", language: "block", cursor: "block"};
        for (const [width, folded] of [[510, ["encoding"]], [490, ["encoding", "language"]], [410, ["encoding", "language", "cursor"]]] as const) {
            await document.resizeTo(width);
            for (const item of ["encoding", "language", "cursor"] as const)
                await document.barItem(item).waitForStyle("display", (folded as readonly string[]).includes(item) ? "none" : shown[item]);
            assert.equal(await document.barFits(), true, `the bar fits at ${width} px`);
        }

        await document.openFolded("language");
        await document.waitForMenuAt("document-language-menu", "bar-overflow");
    });

    suite.test(OpenLocalShell, "large Raw text counts and a long line number shrink, the overflow menu stays in the bar", async (fixture) => {
        const document = await fixture.open("long-endings.ini");
        await document.waitForMode("raw");
        await document.waitForBarText("new-line-ending", "LF 9894 · CRLF 1100 · CR 7");
        await document.pressInText("Control+End");

        for (const width of [700, 530, 510, 490, 430, 410, 340]) {
            await document.resizeTo(width);
            assert.equal(await document.barFits(), true, `the bar fits at ${width} px`);
        }
        await document.openFolded("encoding");
        await document.waitForMenuAt("document-encoding-menu", "bar-overflow");
    });

    suite.test(OpenLocalShell, "the Raw text bar counts each line ending and the escaped bytes as the text changes", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1 · CR 1");
        await document.waitForBarText("escaped", "1 escaped");

        await document.chooseNewLineEnding("cr");
        await document.typeAtEnd("\nx");
        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1 · CR 2");

        // The end of "name = Caf" + 0xE9 on line 2.
        await document.pressInText("Control+Home");
        await document.press("ArrowDown");
        await document.press("End");
        await document.press("Backspace");
        await document.barItem("escaped").waitForAttribute("hidden", true);

        // Only counts above 0 show, a text without line breaks the ending for new lines.
        await document.pressInText("Control+A");
        await document.type("x");
        await document.waitForBarText("new-line-ending", "CR 0");
        await document.type("\ny");
        await document.waitForBarText("new-line-ending", "CR 1");
    });

    suite.test(OpenLocalShell, "a lone CR before an empty line shows a banner whose Go to line goes there", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        await document.typeAtEnd("\nz");

        // Line 4 loses its text "end" and keeps its LF, after line 3's lone CR.
        await document.pressInText("Control+Home");
        for (const key of ["ArrowDown", "ArrowDown", "ArrowDown", "End", "Backspace", "Backspace", "Backspace"])
            await document.press(key);
        await document.waitForLoneCrBanner(true);
        assert.match(await document.loneCrBannerText(), /Line 3 ends with a lone CR and line 4 is empty/);
        await document.waitForMarkers(["1:CRLF", "3:CR~"], ["2:E9"]);
        await document.waitForEndingHover(3, "Lone CR (0x0D) before an empty line. Saved, the two read back as one CRLF.");

        await document.pressInText("Control+Home");
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 3, Col 12");
        await document.press("ArrowDown");
        await document.type("x");
        await document.waitForLoneCrBanner(false);
    });

    suite.test(OpenLocalShell, "several lone CRs before an empty line are counted and Go to line steps through them", async (fixture) => {
        const document = await fixture.open("lone-crs.txt");

        // Lines 2, 4 and 6 lose their letter and keep their LF, after the lone CRs of lines 1, 3 and 5.
        await document.pressInText("Control+Home");
        for (const key of ["ArrowDown", "End", "Backspace", "ArrowDown", "ArrowDown", "End", "Backspace", "ArrowDown", "ArrowDown", "End", "Backspace"])
            await document.press(key);
        await document.waitForLoneCrBannerText(
            "Line 1 ends with a lone CR before the empty line 2, and 2 more like it. Saved, each such pair reads back as one CRLF.",
        );

        // From line 6 it goes to the first again, then on to the next each time.
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 1, Col 2");
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 3, Col 2");
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 5, Col 2");
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 1, Col 2");

        // Before the end of a line with a lone CR, that line's end comes next.
        await document.pressInText("Control+Home");
        await document.press("ArrowDown");
        await document.press("ArrowDown");
        await document.goToLoneCr();
        await document.waitForBarText("cursor", "Ln 3, Col 2");

        await document.press("ArrowDown");
        await document.type("x");
        await document.waitForLoneCrBannerText(
            "Line 1 ends with a lone CR before the empty line 2, and 1 more like it. Saved, each such pair reads back as one CRLF.",
        );
    });

    suite.test(OpenLocalShell, "Raw text goes to Text after a confirm that counts the lines whose ending changes", async (fixture) => {
        const document = await fixture.open("mixed.txt");
        assert.equal(await document.mode(), "raw");
        await document.waitForMarkers(["1:CRLF", "2:CRLF"], []);

        // Line 3, column 3.
        await document.pressInText("Control+Home");
        for (const key of ["ArrowDown", "ArrowDown", "ArrowRight", "ArrowRight"])
            await document.press(key);
        await document.chooseMode("text");
        await document.waitForSwitchConfirm("text", true);
        await document.waitForSwitchToTextEffect("2 lines change their ending to LF.");
        await document.confirmSwitch("text");

        await document.waitForMode("text");
        await document.waitForSwitchConfirm("text", false);
        await document.waitForBarText("line-ending", "LF");
        await document.waitForBarText("cursor", "Ln 3, Col 3");
        await document.waitForMarkers([], []);
        await document.waitForDirty(true);

        // The switch is not a step an undo takes back.
        await document.pressInText("Control+Z");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("mixed.txt"), mixedEndings.replaceAll("\r\n", "\n"));
    });

    suite.test(OpenLocalShell, "Stay in Raw text and Escape keep Raw text, Escape gives the focus back to the text", async (fixture) => {
        const document = await fixture.open("mixed.txt");

        await document.chooseMode("text");
        await document.waitForSwitchConfirm("text", true);
        await document.cancelSwitch("text");
        await document.waitForSwitchConfirm("text", false);
        await document.waitForMode("raw");

        await document.chooseMode("text");
        await document.waitForSwitchConfirm("text", true);
        await document.press("Escape");
        await document.waitForSwitchConfirm("text", false);
        await document.waitForMode("raw");
        await document.waitForMarkers(["1:CRLF", "2:CRLF"], []);
        await document.waitForDirty(false);

        // Escape gives the focus back to the text.
        await document.waitForTextFocused();
        await document.type("x");
        await document.waitForDirty(true);
    });

    suite.test(OpenLocalShell, "Text goes to Raw text after its confirm and back without changes, clean", async (fixture) => {
        const document = await fixture.open("notes.txt");

        await document.chooseMode("raw");
        await document.waitForSwitchConfirm("raw", true);
        await document.confirmSwitch("raw");
        await document.waitForMode("raw");
        await document.waitForSwitchConfirm("raw", false);
        await document.waitForBarText("new-line-ending", `LF ${script.split("\n").length - 1}`);
        await document.waitForDirty(false);

        await document.chooseMode("text");
        await document.waitForSwitchConfirm("text", true);
        assert.equal(await document.switchToTextEffectHidden(), true);
        await document.confirmSwitch("text");
        await document.waitForMode("text");
        await document.waitForDirty(false);
    });

    suite.test(OpenLocalShell, "Stay in Text keeps the undo history, a switch keeps the edits but not their undo", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.typeAtEnd("!");
        await document.waitForDirty(true);

        await document.chooseMode("raw");
        await document.waitForSwitchConfirm("raw", true);
        await document.cancelSwitch("raw");
        await document.waitForSwitchConfirm("raw", false);
        await document.waitForMode("text");
        await document.pressInText("Control+Z");
        await document.waitForDirty(false);

        await document.typeAtEnd("?");
        await document.switchMode("raw");
        await document.waitForDirty(true);
        await document.pressInText("Control+Z");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("notes.txt"), `${script}?`);
    });

    suite.test(OpenLocalShell, "Text is not offered while new lines end in CR in Raw text", async (fixture) => {
        const document = await fixture.open("mixed.txt");
        assert.equal(await document.modeDisabled("text"), false);

        await document.chooseNewLineEnding("cr");
        await document.waitForNewLineEnding("cr");
        await document.waitForModeDisabled("text", true);
        assert.equal(await document.modeTooltip("text"), "Not available while new lines end in CR. Choose LF or CRLF for new lines first.");

        await document.chooseNewLineEnding("crlf");
        await document.waitForModeDisabled("text", false);
        await document.chooseMode("text");
        await document.waitForSwitchToTextEffect("4 lines change their ending to CRLF.");
    });

    suite.test(OpenLocalShell, "Text is not offered while Raw text holds escaped bytes, the tooltip says how many", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        assert.equal(await document.modeDisabled("text"), true);
        assert.equal(await document.modeTooltip("text"), "Not available: 1 escaped byte");

        // The end of "name = Caf" + 0xE9 on line 2.
        await document.pressInText("Control+Home");
        await document.press("ArrowDown");
        await document.press("End");
        await document.press("Backspace");
        await document.barItem("escaped").waitForAttribute("hidden", true);
        assert.equal(await document.modeDisabled("text"), false);
        assert.equal(await document.modeTooltip("text"), "");

        // Text takes the ending for new lines: the LF of line 2 and the lone CR of line 3 change.
        await document.chooseNewLineEnding("crlf");
        await document.waitForNewLineEnding("crlf");
        await document.chooseMode("text");
        await document.waitForSwitchToTextEffect("2 lines change their ending to CRLF.");
        await document.confirmSwitch("text");
        await document.waitForMode("text");
        await document.waitForBarText("line-ending", "CRLF");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), "[core]\r\nname = Caf\r\nretries = 3\r\nend");
    });

    suite.test(OpenLocalShell, "a read-only document switches modes and stays clean, also when endings change", async (fixture) => {
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o644);
        fixture.writeBytes("locked.txt", mixedEndings);
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o444);
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.mode(), "raw");

        await document.chooseMode("text");
        await document.waitForSwitchToTextEffect("2 lines change their ending to LF.");
        await document.confirmSwitch("text");
        await document.waitForMode("text");
        await document.waitForBarText("line-ending", "LF");
        await document.switchMode("raw");
        await document.waitForDirty(false);

        // Raw text shows the file again, not the endings Text gave the lines.
        await document.waitForMarkers(["1:CRLF", "2:CRLF"], []);
        await document.waitForBarText("new-line-ending", "LF 4 · CRLF 2");
        assert.equal(fixture.readBytes("locked.txt"), mixedEndings);
    });

    suite.test(OpenLocalShell, "a binary file opens in Hex with its bytes, the bar names the byte under the cursor", async (fixture) => {
        const document = await fixture.open("data.bin");
        assert.equal(await document.mode(), "hex");
        assert.equal(await document.selectedModeTab(), "hex");
        await document.waitForBytesPerRow(16);
        await document.waitForHexRows(hexRows(binary, 16));
        await document.waitForHexCursor(0);
        await document.waitForBarText("hex-offset", "0x00000000 (0)");
        await document.waitForBarText("hex-byte", "Byte 0x89 (137)");
        await document.waitForBarText("hex-size", `${binary.length} bytes`);

        // Raw text shows any bytes, Text comes after it where it can.
        assert.equal(await document.modeDisabled("raw"), false);
        assert.equal(await document.modeDisabled("text"), true);
        assert.equal(await document.modeTooltip("text"), "Not available: the file looks binary. Raw text shows every byte of it.");
    });

    suite.test(OpenLocalShell, "the Hex cursor follows the keys and the clicks", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForBytesPerRow(16);

        await document.clickHexByte(4);
        await document.waitForHexCursor(4);
        await document.waitForBarText("hex-byte", "Byte 0x0D (13) CR");
        await document.waitForHexFocused();
        await document.press("ArrowRight");
        await document.waitForHexCursor(5);
        await document.waitForBarText("hex-offset", "0x00000005 (5)");
        await document.waitForBarText("hex-byte", "Byte 0x0A (10) LF");
        await document.press("ArrowDown");
        await document.waitForHexCursor(21);
        await document.press("End");
        await document.waitForHexCursor(31);
        await document.press("Control+End");
        await document.waitForHexCursor(binary.length - 1);
        await document.press("Home");
        await document.waitForHexCursor(32);
        await document.press("ArrowUp");
        await document.waitForHexCursor(16);
        await document.press("Control+Home");
        await document.waitForHexCursor(0);
        // Three rows are less than a page: to the last row and back to the first, in the same column.
        await document.press("PageDown");
        await document.waitForHexCursor(32);
        await document.press("PageUp");
        await document.waitForHexCursor(0);
        await document.clickHexByte(18, "ascii");
        await document.waitForHexCursor(18);
    });

    suite.test(OpenLocalShell, "Hex shows the edits, Ctrl+S saves them, Raw text keeps its cursor and undo, Hex its cursor", async (fixture) => {
        const document = await fixture.open("mixed.txt");
        await document.typeAtEnd("x");
        await document.waitForDirty(true);
        await document.waitForBarText("cursor", "Ln 7, Col 2");
        const edited = `${mixedEndings}x`;

        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexFocused();
        await document.waitForHexRows(hexRows(edited, 16));
        await document.press("ArrowDown");
        await document.press("ArrowRight");
        await document.waitForHexCursor(17);
        await document.press("Control+S");
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("mixed.txt"), edited);

        await document.chooseMode("raw");
        await document.waitForMode("raw");
        await document.waitForTextFocused();
        await document.waitForBarText("cursor", "Ln 7, Col 2");
        await document.waitForMarkers(["1:CRLF", "2:CRLF"], []);
        await document.press("Control+Z");
        await document.waitForDirty(true);

        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexCursor(17);
        await document.waitForHexRows(hexRows(mixedEndings, 16));
    });

    suite.test(OpenLocalShell, "from Hex the mode of the model comes back at once, the other one asks first", async (fixture) => {
        const document = await fixture.open("notes.txt");
        await document.typeAtEnd("x");
        await document.waitForDirty(true);
        await document.waitForBarText("cursor", "Ln 3, Col 2");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexRows(hexRows(`${script}x`, 16));
        await document.chooseMode("text");
        await document.waitForMode("text");
        await document.waitForTextFocused();
        await document.waitForBarText("cursor", "Ln 3, Col 2");
        await document.press("Control+Z");
        await document.waitForDirty(false);

        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.chooseMode("raw");
        await document.waitForSwitchConfirm("raw", true);
        assert.equal(await document.switchCancelText("raw"), "Stay in Hex");
        await document.cancelSwitch("raw");
        await document.waitForSwitchConfirm("raw", false);
        await document.waitForHexFocused();
        assert.equal(await document.mode(), "hex");

        await document.chooseMode("raw");
        await document.confirmSwitch("raw");
        await document.waitForMode("raw");
        await document.waitForTextFocused();
    });

    suite.test(OpenLocalShell, "a binary file goes to Raw text without a confirm, Hex shows the same bytes after it", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.chooseMode("raw");
        await document.waitForMode("raw");
        await document.waitForTextFocused();
        // 0xC4 0x89 is UTF-8, the first 0x89 is not.
        await document.waitForBarText("escaped", "1 escaped");
        await document.waitForDirty(false);

        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexRows(hexRows(binary, 16));
        await document.waitForDirty(false);
    });

    suite.test(OpenLocalShell, "a narrow Hex view shows 8 bytes per row, a wide one 16, the cursor stays on its byte", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForBytesPerRow(16);
        await document.clickHexByte(20);
        await document.waitForHexCursor(20);

        await document.makeNarrow();
        await document.waitForBytesPerRow(8);
        await document.waitForHexRows(hexRows(binary, 8));
        await document.waitForHexCursor(20);
        await document.press("ArrowDown");
        await document.waitForHexCursor(28);

        await document.makeWide();
        await document.waitForBytesPerRow(16);
        await document.waitForHexRows(hexRows(binary, 16));
        await document.waitForHexCursor(28);
    });

    suite.test(OpenLocalShell, "a large file in Hex has elements only for the rows in sight, Ctrl+End shows the last", async (fixture) => {
        // 65,536 rows of 16 bytes and a row of one.
        const large = `${"\0".repeat(1024 * 1024)}!`;
        fixture.writeBytes("data.bin", large);
        const document = await fixture.open("data.bin");
        await document.waitForBytesPerRow(16);
        await document.waitForFirstHexRows(hexRows(large.slice(0, 32), 16));

        await document.clickHexByte(0);
        await document.press("Control+End");
        await document.waitForHexCursor(1048576);
        const rows = await document.hexRows();
        assert.deepEqual(rows.at(-1), {offset: "00100000", hex: "21", ascii: "!"});
        assert.equal(await document.hexRowInView("00100000"), true);
        assert.ok(await document.hexRowElementCount() < 100);
    });

    suite.test(OpenLocalShell, "an empty file in Hex shows no rows, the keys keep the cursor at 0", async (fixture) => {
        // The file is listed already; its bytes are read when it opens.
        fixture.write("readme", "");
        const document = await fixture.open("readme");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexFocused();
        await document.press("ArrowRight");
        await document.press("Control+End");
        await document.waitForHexCursor(0);
        assert.deepEqual(await document.hexRows(), []);

        // Nothing to select and nothing to copy: the one copy below is the first the clipboard takes.
        await document.press("Control+A");
        await document.press("Shift+ArrowRight");
        await document.press("Control+C");
        await document.waitForHexSelection(null);
        await document.chooseMode("text");
        await document.waitForMode("text");
        await document.typeAtEnd("x");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        assert.equal(await document.copyFromHex(), "78");
        assert.equal(await document.hexView().attribute("data-test-copies"), "1");
    });

    suite.test(OpenLocalShell, "a read-only document's Hex shows the file's bytes, also after Text changed the endings", async (fixture) => {
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o644);
        fixture.writeBytes("locked.txt", mixedEndings);
        fs.chmodSync(fixture.pathOf("locked.txt"), 0o444);
        const document = await fixture.open("locked.txt");
        await document.switchMode("text");

        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexRows(hexRows(mixedEndings, 16));
        assert.equal(await document.isDirty(), false);
        await document.press("Control+A");
        await document.waitForHexSelection({begin: 0, end: mixedEndings.length});
        assert.equal(await document.copyFromHex(), hexOf(mixedEndings));
    });

    suite.test(OpenLocalShell, "the arrow keys walk the mode strip to Hex and back, the focus stays on the strip", async (fixture) => {
        const document = await fixture.open("mixed.txt");
        await document.focusModeTab("raw");
        await document.press("ArrowRight");
        await document.waitForMode("hex");
        await document.waitForModeTabFocused("hex");

        await document.press("ArrowLeft");
        await document.waitForMode("raw");
        await document.waitForModeTabFocused("raw");
    });

    suite.test(OpenLocalShell, "the lone CR banner's Go to line in Hex shows the text at that line", async (fixture) => {
        const document = await fixture.open("legacy.ini");
        await document.typeAtEnd("\nz");
        // Line 4 loses its text "end" and keeps its LF, after line 3's lone CR.
        await document.pressInText("Control+Home");
        for (const key of ["ArrowDown", "ArrowDown", "ArrowDown", "End", "Backspace", "Backspace", "Backspace"])
            await document.press(key);
        await document.waitForLoneCrBanner(true);
        await document.pressInText("Control+Home");
        await document.chooseMode("hex");
        await document.waitForMode("hex");

        await document.goToLoneCr();
        await document.waitForMode("raw");
        await document.waitForTextFocused();
        await document.waitForBarText("cursor", "Ln 3, Col 12");
    });

    suite.test(OpenLocalShell, "Reload in Hex shows the file's bytes", async (fixture) => {
        const onDisk = "changed on disk\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onDisk);
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexRows(hexRows(`${script}# typed`, 16));
        await document.press("Control+A");
        await document.waitForHexSelection({begin: 0, end: script.length + 7});
        await document.waitForBarText("hex-size", `${script.length + 7} bytes`);

        await fixture.saveIntoConflict(document);
        await document.reload();
        await document.waitForDirty(false);
        await document.waitForHexRows(hexRows(onDisk, 16));
        // Other bytes: the selection is gone.
        await document.waitForHexSelection(null);
        await document.waitForBarText("hex-size", `${onDisk.length} bytes`);
    });

    suite.test(OpenLocalShell, "fewer bytes keep the selection on them, a selection wholly past the end ends", async (fixture) => {
        // Bytes 0 to 20, "echo hello" at 10.
        const inside = await fixture.open("deploy.sh");
        await inside.chooseMode("hex");
        await inside.waitForMode("hex");
        await inside.clickHexByte(19);
        await inside.press("Shift+ArrowUp");
        await inside.waitForHexSelection({begin: 3, end: 20});
        await inside.chooseMode("text");
        await inside.waitForMode("text");
        await inside.replaceAll("echo hello", "x");
        await inside.chooseMode("hex");
        await inside.waitForMode("hex");
        await inside.waitForHexRows(hexRows("#!/bin/sh\nx\n", 16));
        await inside.waitForHexSelection({begin: 3, end: 12});

        const past = await fixture.open("notes.txt");
        await past.chooseMode("hex");
        await past.waitForMode("hex");
        await past.clickHexByte(15);
        await past.press("Shift+End");
        await past.waitForHexSelection({begin: 15, end: 16});
        await past.press("Shift+ArrowDown");
        await past.waitForHexSelection({begin: 15, end: 21});
        await past.chooseMode("text");
        await past.waitForMode("text");
        await past.replaceAll("echo hello", "x");
        await past.chooseMode("hex");
        await past.waitForMode("hex");
        await past.waitForHexCursor(11);
        await past.waitForHexSelection(null);
        await past.barItem("hex-selection").waitForAttribute("hidden", true);
    });

    suite.test(OpenLocalShell, "Shift and the keys select in Hex, Ctrl+C copies hex from the hex column, text from the ASCII one", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));
        await document.barItem("hex-selection").waitForAttribute("hidden", true);

        // Without a selection Ctrl+C copies the cursor's byte.
        await document.clickHexByte(0);
        await document.waitForHexFocused();
        assert.equal(await document.copyFromHex(), "89");

        await document.clickHexByte(1);
        await document.press("Shift+ArrowRight");
        await document.press("Shift+ArrowRight");
        await document.waitForHexSelection({begin: 1, end: 4});
        await document.waitForHexCursor(3);
        await document.waitForBarText("hex-selection", "Sel 3");
        assert.equal(await document.copyFromHex(), "50 4E 47");

        // A lone 0x89 is no UTF-8 and copies as U+FFFD, C4 89 is one character.
        await document.clickHexByte(32, "ascii");
        await document.waitForHexPane("ascii");
        await document.waitForHexSelection(null);
        await document.press("Shift+ArrowRight");
        await document.press("Shift+ArrowRight");
        await document.waitForHexSelection({begin: 32, end: 35});
        assert.equal(await document.copyFromHex(), "�<&");
        await document.press("Shift+ArrowLeft");
        await document.press("Shift+ArrowLeft");
        await document.press("Shift+ArrowLeft");
        await document.waitForHexSelection({begin: 31, end: 33});
        assert.equal(await document.copyFromHex(), "ĉ");

        // Ctrl+A selects all, a switch of the mode keeps the selection, a step without Shift ends it.
        await document.press("Control+A");
        await document.waitForHexSelection({begin: 0, end: binary.length});
        await document.waitForBarText("hex-selection", `Sel ${binary.length}`);
        await document.chooseMode("raw");
        await document.waitForMode("raw");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexSelection({begin: 0, end: binary.length});
        await document.press("ArrowLeft");
        await document.waitForHexSelection(null);
        await document.barItem("hex-selection").waitForAttribute("hidden", true);
    });

    suite.test(OpenLocalShell, "screen readers hear where the Hex cursor is, Tab moves it to the other column and leaves at the ends", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));
        assert.deepEqual(await document.hexAccessibility(), {
            role: "application",
            describedBy: ["hex-position", "hex-keys"],
            live: "polite",
            atomic: "true",
        });
        // Taking the focus reads the view's description with the cursor.
        await document.clickHexByte(0);
        await document.waitForHexFocused();
        await document.waitForHexPosition("Offset 0x00000000 (0), byte 0x89 (137), hex column");

        await document.recordHexAnnouncements();
        await document.press("ArrowRight");
        await document.waitForHexAnnouncement("Offset 0x00000001 (1), byte 0x50 (80) 'P', hex column");
        await document.press("Shift+ArrowRight");
        await document.waitForHexAnnouncement("Offset 0x00000002 (2), byte 0x4E (78) 'N', hex column, 2 bytes selected");
        await document.press("Shift+ArrowLeft");
        await document.waitForHexAnnouncement("Offset 0x00000001 (1), byte 0x50 (80) 'P', hex column, 1 byte selected");
        await document.press("Shift+ArrowRight");

        // Tab takes the cursor and the selection to the ASCII column, where Ctrl+C copies text.
        await document.press("Tab");
        await document.waitForHexPane("ascii");
        await document.waitForHexAnnouncement("Offset 0x00000002 (2), byte 0x4E (78) 'N', ASCII column, 2 bytes selected");
        await document.waitForHexFocused();
        // Each step is one announcement, also where it moves the cursor and the selection's start.
        assert.deepEqual(await document.hexAnnouncements(), [
            "Offset 0x00000001 (1), byte 0x50 (80) 'P', hex column",
            "Offset 0x00000002 (2), byte 0x4E (78) 'N', hex column, 2 bytes selected",
            "Offset 0x00000001 (1), byte 0x50 (80) 'P', hex column, 1 byte selected",
            "Offset 0x00000002 (2), byte 0x4E (78) 'N', hex column, 2 bytes selected",
            "Offset 0x00000002 (2), byte 0x4E (78) 'N', ASCII column, 2 bytes selected",
        ]);
        assert.equal(await document.copyFromHex(), "PN");

        // Tab in the ASCII column and Shift+Tab in the hex one leave the view, the keys back return to that column,
        // which the description tells as the focus comes back, without the live region.
        await document.recordHexAnnouncements();
        await document.press("Tab");
        await document.waitForHexFocusLeft("forward");
        await document.press("Shift+Tab");
        await document.waitForHexFocused();
        await document.waitForHexPane("ascii");
        await document.waitForHexPosition("Offset 0x00000002 (2), byte 0x4E (78) 'N', ASCII column, 2 bytes selected");
        assert.deepEqual(await document.hexAnnouncements(), []);
        await document.press("Shift+Tab");
        await document.waitForHexPane("bytes");
        await document.waitForHexFocused();
        assert.equal(await document.copyFromHex(), "50 4E");
        await document.press("Shift+Tab");
        await document.waitForHexFocusLeft("back");
        await document.press("Tab");
        await document.waitForHexFocused();
        await document.waitForHexPane("bytes");

        // Tab with Alt is not the view's: the cursor stays in its column. The press returns once the page handled it.
        await document.press("Alt+Tab");
        assert.equal(await document.hexView().attribute("data-test-pane"), "bytes");

        // A click in the other column moves the cursor and its column in one announcement.
        await document.recordHexAnnouncements();
        await document.clickHexByte(5, "ascii");
        await document.waitForHexAnnouncement("Offset 0x00000005 (5), byte 0x0A (10) LF, ASCII column");
        assert.deepEqual(await document.hexAnnouncements(), ["Offset 0x00000005 (5), byte 0x0A (10) LF, ASCII column"]);

        // Ctrl+A selects all and says so.
        const last = binary.length - 1;
        await document.press("Control+A");
        await document.waitForHexAnnouncement(
            `Offset 0x${last.toString(16).toUpperCase().padStart(8, "0")} (${last}), byte 0x21 (33) '!', ASCII column, ${binary.length} bytes selected`,
        );

        // A file without bytes says so, from the switch to Hex on.
        fixture.write("readme", "");
        const empty = await fixture.open("readme");
        await empty.chooseMode("hex");
        await empty.waitForMode("hex");
        await empty.waitForHexFocused();
        await empty.waitForHexPosition("Empty file, hex column");
        await empty.press("Tab");
        await empty.waitForHexAnnouncement("Empty file, ASCII column");
        await empty.press("Shift+Tab");
        await empty.waitForHexAnnouncement("Empty file, hex column");
    });

    suite.test(OpenLocalShell, "the Hex view speaks only while it has the focus, find speaks only in its widget", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));
        await document.clickHexByte(0);
        await document.waitForHexFocused();
        const match = "Offset 0x0000000F (15), byte 0x52 (82) 'R', ASCII column, 4 bytes selected";

        // Typing in the find field: the count speaks, the view only follows in its description.
        await document.recordHexAnnouncements();
        await document.press("Control+F");
        await document.waitForHexFind(true);
        await document.findInHex("IHDR", "text");
        await document.waitForHexFindCount("1 of 1");
        await document.waitForHexPosition(match);
        assert.equal(await document.hexFindCountLive(), "polite");
        assert.deepEqual(await document.hexAnnouncements(), []);

        // With the focus back in the view the count is quiet and a match in the other column is one announcement.
        await document.clickHexByte(0);
        await document.waitForHexFocused();
        await document.waitForHexPane("bytes");
        assert.equal(await document.hexFindCountLive(), "off");
        await document.recordHexAnnouncements();
        await document.press("F3");
        await document.waitForHexAnnouncement(match);
        assert.deepEqual(await document.hexAnnouncements(), [match]);

        // Tab from the ASCII column goes into the open widget, Shift+Tab from there back to the view.
        await document.press("Tab");
        await document.waitForHexFindFocused();
        await document.press("Shift+Tab");
        await document.waitForHexFocused();
        await document.waitForHexPane("ascii");

        // Go to offset gives the focus back to the view, whose description tells where the cursor went.
        await document.recordHexAnnouncements();
        await document.press("Control+G");
        await document.waitForHexGoTo(true);
        await document.type("2");
        await document.press("Enter");
        await document.waitForHexFocused();
        await document.waitForHexPosition("Offset 0x00000002 (2), byte 0x4E (78) 'N', ASCII column");
        assert.deepEqual(await document.hexAnnouncements(), []);
    });

    suite.test(OpenLocalShell, "find in Hex selects a match, Enter, F3, Shift+Enter and the buttons step through all and wrap", async (fixture) => {
        // Three NULs start at 8, 19 and 26; 16 and 17 are only two.
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));
        await document.clickHexByte(0);
        await document.press("Control+F");
        await document.waitForHexFind(true);
        await document.waitForFind(true);

        await document.findInHex("00 00 00", "hex");
        await document.waitForHexSelection({begin: 8, end: 11});
        await document.waitForHexFindCount("1 of 3");
        await document.waitForHexMatchCount("bytes", 9);
        await document.waitForHexMatchCount("ascii", 9);
        await document.press("Enter");
        await document.waitForHexSelection({begin: 19, end: 22});
        await document.waitForHexFindCount("2 of 3");
        await document.press("F3");
        await document.waitForHexSelection({begin: 26, end: 29});
        await document.waitForHexCursor(28);
        await document.waitForHexFindCount("3 of 3");
        await document.press("Enter");
        await document.waitForHexSelection({begin: 8, end: 11});
        await document.waitForHexFindCount("1 of 3");
        await document.press("Shift+Enter");
        await document.waitForHexSelection({begin: 26, end: 29});
        await document.clickHexFind("previous");
        await document.waitForHexSelection({begin: 19, end: 22});
        await document.clickHexFind("next");
        await document.waitForHexSelection({begin: 26, end: 29});

        // Off a match the count has no index, the next match is the one after the cursor.
        await document.clickHexByte(17);
        await document.waitForHexFindCount("? of 3");
        await document.press("F3");
        await document.waitForHexSelection({begin: 19, end: 22});
        await document.press("Shift+F3");
        await document.waitForHexSelection({begin: 8, end: 11});
    });

    suite.test(OpenLocalShell, "find in Hex takes text, tells hex it cannot read and no match, Escape closes it and F3 goes on", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));
        await document.find();
        await document.waitForHexFind(true);

        await document.findInHex("IHDR", "text");
        await document.waitForHexSelection({begin: 12, end: 16});
        await document.waitForHexFindCount("1 of 1");
        await document.findInHex("0g", "hex");
        await document.waitForHexFindCount("Not hex bytes");
        await document.waitForHexMatchCount("bytes", 0);
        await document.findInHex("ff ff", "hex");
        await document.waitForHexFindCount("No results");
        await document.waitForHexSelection({begin: 12, end: 16});
        await document.waitForHexFindStepEnabled(false);
        // Typing searches from the selection's start.
        await document.findInHex("0x00,0x00,0x00", "hex");
        await document.waitForHexSelection({begin: 19, end: 22});
        await document.waitForHexFindCount("2 of 3");

        await document.press("Escape");
        await document.waitForHexFind(false);
        await document.waitForFind(false);
        await document.waitForHexFocused();
        await document.waitForHexMatchCount("bytes", 0);
        await document.press("F3");
        await document.waitForHexSelection({begin: 26, end: 29});
        await document.press("Shift+F3");
        await document.waitForHexSelection({begin: 19, end: 22});
        await document.waitForHexFind(false);

        // Opened again it keeps what it looked for.
        await document.press("Control+F");
        await document.waitForHexFind(true);
        await document.waitForHexFindCount("2 of 3");
        await document.clickHexFind("close");
        await document.waitForHexFind(false);
        await document.waitForHexFocused();
    });

    suite.test(OpenLocalShell, "find in Hex scrolls a match into sight and tints it across two rows", async (fixture) => {
        // Rows of 16: the match starts at 0xBBD, in the row 0xBB0, and ends in the next one.
        const bytes = `${"-".repeat(3005)}needle${"-".repeat(1000)}`;
        // The file is listed already; its bytes are read when it opens.
        fixture.writeBytes("notes.txt", bytes);
        const document = await fixture.open("notes.txt");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForBytesPerRow(16);
        await document.press("Control+F");
        await document.findInHex("needle", "text");
        await document.waitForHexSelection({begin: 3005, end: 3011});
        await document.waitForHexMatchCount("bytes", 6);
        assert.equal(await document.hexRowInView("00000BC0"), true);
    });

    suite.test(OpenLocalShell, "Go to offset by Ctrl+G and the bar takes hex after 0x or decimal, refuses what it cannot go to", async (fixture) => {
        const bytes = "-".repeat(4096);
        // The file is listed already; its bytes are read when it opens.
        fixture.writeBytes("notes.txt", bytes);
        const document = await fixture.open("notes.txt");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForBytesPerRow(16);
        await document.clickHexByte(1);
        await document.press("Shift+ArrowRight");
        await document.waitForHexSelection({begin: 1, end: 3});

        await document.press("Control+G");
        await document.waitForHexGoTo(true);
        await document.type("0xFA0");
        await document.press("Enter");
        await document.waitForHexCursor(4000);
        await document.waitForHexGoTo(false);
        await document.waitForHexFocused();
        await document.waitForHexSelection(null);
        assert.equal(await document.hexRowInView("00000FA0"), true);

        await document.goToOffset();
        await document.waitForHexGoTo(true);
        await document.type("17");
        await document.press("Enter");
        await document.waitForHexCursor(17);

        await document.press("Control+G");
        await document.type("4096");
        await document.press("Enter");
        await document.waitForGoToRefusal("Past the end, the last byte is at 0x00000FFF (4095)");
        await document.press("Control+A");
        await document.type("FA0");
        await document.press("Enter");
        await document.waitForGoToRefusal("Not an offset: hex after 0x, else decimal");
        await document.press("Escape");
        await document.waitForHexGoTo(false);
        await document.waitForHexFocused();
        await document.waitForHexCursor(17);

        fixture.write("readme", "");
        const empty = await fixture.open("readme");
        await empty.chooseMode("hex");
        await empty.waitForMode("hex");
        await empty.press("Control+G");
        await empty.type("0");
        await empty.press("Enter");
        await empty.waitForGoToRefusal("The file has no bytes");
        await empty.press("Escape");
        await empty.press("Control+F");
        await empty.findInHex("00", "hex");
        await empty.waitForHexFindCount("No results");
    });

    suite.test(OpenLocalShell, "the editor's keys work in the find and Go to offset fields, the two take turns", async (fixture) => {
        // "l" (6C) twice in "hello", at 17 and 18.
        const document = await fixture.open("notes.txt");
        await document.typeAtEnd("x");
        await document.waitForDirty(true);
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.press("Control+F");
        await document.type("6c");
        await document.waitForHexSelection({begin: 17, end: 18});
        await document.waitForHexFindCount("1 of 2");
        await document.press("Control+S");
        await document.waitForDirty(false);
        await document.waitForHexFind(true);

        await document.press("Control+G");
        await document.waitForHexFind(false);
        await document.waitForHexGoTo(true);
        await document.waitForHexMatchCount("bytes", 0);
        await document.press("F3");
        await document.waitForHexGoTo(false);
        await document.waitForHexSelection({begin: 18, end: 19});
        await document.waitForHexFocused();
        await document.waitForHexFind(false);

        // The bar's Find closes Go to offset, Escape in the view closes find, a click elsewhere Go to offset.
        await document.press("Control+G");
        await document.waitForHexGoTo(true);
        await document.find();
        await document.waitForHexGoTo(false);
        await document.waitForHexFind(true);
        await document.clickHexByte(0);
        await document.press("Escape");
        await document.waitForHexFind(false);
        await document.press("Control+G");
        await document.waitForHexGoTo(true);
        await document.clickHexByte(1);
        await document.waitForHexGoTo(false);
        await document.waitForHexCursor(1);
    });

    suite.test(OpenLocalShell, "find in a narrow tab fits, a match in the first row shows below it, text moves the cursor to ASCII", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.makeNarrow();
        await document.waitForBytesPerRow(8);
        await document.barItem("go-to-offset").waitForStyle("display", "none");
        await document.clickHexByte(20);
        await document.press("Control+F");
        await document.waitForHexFind(true);
        assert.equal(await document.hexFindWithinView(), true);

        // Typed without a click: the field has the focus, it looks for hex bytes first.
        await document.type("PNG");
        await document.waitForHexFindCount("Not hex bytes");
        await document.waitForHexFindStepEnabled(false);
        await document.findInHex("PNG", "text");
        await document.waitForHexSelection({begin: 1, end: 4});
        await document.waitForHexFindStepEnabled(true);
        await document.waitForHexPane("ascii");
        assert.equal(await document.hexByteUncovered(1, "bytes"), true);
        assert.equal(await document.hexByteUncovered(3, "ascii"), true);
        // Ctrl+C in the field copies the field's text, in the view the match.
        await document.press("Escape");
        await document.waitForHexFocused();
        assert.equal(await document.copyFromHex(), "PNG");

        // Opened again its text is selected, typing replaces it.
        await document.press("Control+F");
        await document.findInHex("0d 0a", "hex");
        await document.waitForHexSelection({begin: 4, end: 6});
        await document.waitForHexPane("bytes");
        await document.press("Escape");
        await document.waitForHexFind(false);
        await document.press("Control+F");
        await document.type("00 00 00");
        await document.waitForHexFindCount("1 of 3");
    });

    suite.test(OpenLocalShell, "find counts overlapping matches and a one-byte match, and stops counting at 19999", async (fixture) => {
        fixture.writeBytes("readme", "\0\0\0\0x");
        const document = await fixture.open("readme");
        await document.waitForMode("hex");
        await document.clickHexByte(0);
        await document.press("Control+F");
        await document.findInHex("00 00", "hex");
        await document.waitForHexSelection({begin: 0, end: 2});
        await document.waitForHexFindCount("1 of 3");
        await document.waitForHexMatchCount("bytes", 4);
        await document.press("Enter");
        await document.waitForHexSelection({begin: 1, end: 3});
        await document.press("Enter");
        await document.waitForHexSelection({begin: 2, end: 4});
        await document.waitForHexFindCount("3 of 3");
        await document.findInHex("78", "hex");
        await document.waitForHexSelection({begin: 4, end: 5});
        await document.waitForHexFindCount("1 of 1");
        await document.waitForBarText("hex-selection", "Sel 1");

        fixture.writeBytes("run", "\0".repeat(20_000));
        const many = await fixture.open("run");
        await many.waitForMode("hex");
        await many.clickHexByte(0);
        await many.press("Control+F");
        await many.findInHex("00", "hex");
        await many.waitForHexFindCount("1 of 19999+");
        await many.press("Shift+Enter");
        await many.waitForHexSelection({begin: 19_999, end: 20_000});
        await many.waitForHexFindCount("? of 19999+");

        fixture.writeBytes("deploy.sh", "\0".repeat(19_999));
        const limit = await fixture.open("deploy.sh");
        await limit.waitForMode("hex");
        await limit.clickHexByte(0);
        await limit.press("Control+F");
        await limit.findInHex("00", "hex");
        await limit.press("Shift+Enter");
        await limit.waitForHexFindCount("19999 of 19999");
    });

    suite.test(OpenLocalShell, "find in Hex stays open through a switch of the mode and follows a reload", async (fixture) => {
        const onDisk = "echo echo\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onDisk);
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.press("Control+F");
        await document.findInHex("echo", "text");
        await document.waitForHexSelection({begin: 10, end: 14});
        await document.waitForHexFindCount("1 of 1");

        await document.chooseMode("text");
        await document.waitForMode("text");
        await document.chooseMode("hex");
        await document.waitForMode("hex");
        await document.waitForHexFind(true);
        await document.waitForHexFindCount("1 of 1");

        await fixture.saveIntoConflict(document);
        await document.reload();
        await document.waitForHexRows(hexRows(onDisk, 16));
        await document.waitForHexSelection(null);
        await document.waitForHexFindCount("? of 2");
        await document.waitForHexMatchCount("bytes", 8);
        // The focus is on the reload button, the view's description follows the cursor kept on the last byte.
        await document.waitForHexPosition("Offset 0x00000009 (9), byte 0x0A (10) LF, ASCII column");
    });

    suite.test(OpenLocalShell, "a drag selects bytes in its column, Shift and a click extend the selection, a click ends it", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));

        await document.dragHexBytes(2, 20);
        await document.waitForHexSelection({begin: 2, end: 21});
        await document.waitForHexCursor(20);
        await document.waitForHexPane("bytes");
        await document.waitForHexSelectedCount("bytes", 19);
        await document.waitForHexSelectedCount("ascii", 19);
        await document.shiftClickHexByte(5);
        await document.waitForHexSelection({begin: 2, end: 6});
        await document.waitForHexCursor(5);
        await document.clickHexByte(9);
        await document.waitForHexCursor(9);
        await document.waitForHexSelection(null);

        // Backwards in the ASCII column.
        await document.dragHexBytes(15, 12, "ascii");
        await document.waitForHexSelection({begin: 12, end: 16});
        await document.waitForHexCursor(12);
        await document.waitForHexPane("ascii");
        assert.equal(await document.copyFromHex(), "IHDR");

        // Shift and a click start a selection at the cursor, in the other pane they keep it and move the cursor there.
        await document.clickHexByte(12);
        await document.waitForHexSelection(null);
        await document.waitForHexSelectedCount("bytes", 0);
        await document.shiftClickHexByte(13);
        await document.waitForHexSelection({begin: 12, end: 14});
        await document.waitForHexPane("bytes");
        await document.shiftClickHexByte(15, "ascii");
        await document.waitForHexSelection({begin: 12, end: 16});
        await document.waitForHexPane("ascii");
        assert.equal(await document.copyFromHex(), "IHDR");

        // Only the anchor changes: the cursor stays on byte 0, the rows lose their tint.
        await document.clickHexByte(1);
        await document.press("Shift+ArrowLeft");
        await document.waitForHexSelection({begin: 0, end: 2});
        await document.waitForHexSelectedCount("bytes", 2);
        await document.press("ArrowLeft");
        await document.waitForHexSelection(null);
        await document.waitForHexSelectedCount("bytes", 0);
        await document.waitForHexSelectedCount("ascii", 0);
    });

    suite.test(OpenLocalShell, "a press that stays on its byte is a click, a drag ends when its button is up", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));

        await document.pressHexByte(3);
        await document.moveHeldMouseToHexByte(3, "bytes", 1.3);
        await document.releaseMouseOnHexByte(3, "bytes", 1.3);
        await document.waitForHexCursor(3);
        await document.waitForHexSelection(null);

        // The left button goes up while the right one is held: a move comes, no pointerup.
        const page = fixture.application.page;
        await document.pressHexByte(2);
        await document.moveHeldMouseToHexByte(5);
        await document.waitForHexSelection({begin: 2, end: 6});
        const five = await document.hexByteCenter(5);
        const nine = await document.hexByteCenter(9);
        await page.mouseEventAt("mousePressed", five.x, five.y, "right", ["left", "right"]);
        await page.mouseEventAt("mouseReleased", five.x, five.y, "left", ["right"]);
        await page.mouseEventAt("mouseMoved", nine.x, nine.y, "none", ["right"]);
        await page.nextFrames();
        assert.equal(await document.hexSelectionText(), "2-6");
        await page.mouseEventAt("mouseReleased", nine.x, nine.y, "right", []);
    });

    suite.test(OpenLocalShell, "a drag goes to the nearest byte: across the gap of a group, past a short row, in 8 bytes per row", async (fixture) => {
        const document = await fixture.open("data.bin");
        await document.waitForHexRows(hexRows(binary, 16));

        // Byte 7 ends 2 characters in, byte 8 starts 4 characters in: the gap's middle is at 3.
        await document.dragHexBytes(0, 7, "bytes", 2.4);
        await document.waitForHexSelection({begin: 0, end: 8});
        await document.dragHexBytes(0, 7, "bytes", 3.2);
        await document.waitForHexSelection({begin: 0, end: 9});
        // The last row holds bytes 32 to 40, right of them the hex and the ASCII pane go to byte 40.
        await document.dragHexBytes(35, 40, "bytes", 12);
        await document.waitForHexSelection({begin: 35, end: 41});
        await document.dragHexBytes(33, 40, "ascii", 4);
        await document.waitForHexSelection({begin: 33, end: 41});

        await document.makeNarrow();
        await document.waitForBytesPerRow(8);
        await document.barItem("hex-selection").waitForStyle("display", "none");
        await document.barItem("hex-byte").waitForStyle("display", "none");
        await document.barItem("hex-size").waitForStyle("display", "none");
        await document.waitForBarText("hex-offset", "0x00000028 (40)");
        await document.dragHexBytes(2, 12);
        await document.waitForHexSelection({begin: 2, end: 13});
    });

    suite.test(OpenLocalShell, "a drag held below the Hex view scrolls it and selects on", async (fixture) => {
        // 4,096 rows of 16 bytes.
        const large = "\0".repeat(64 * 1024);
        fixture.writeBytes("data.bin", large);
        const document = await fixture.open("data.bin");
        await document.waitForBytesPerRow(16);
        await document.waitForFirstHexRows(hexRows(large.slice(0, 32), 16));
        const rowsInSight = await document.hexRowElementCount();

        await document.pressHexByte(0);
        await document.moveHeldMouseByHex("below", 40);
        const selection = await document.waitForHexSelectionPast((rowsInSight + 20) * 16);
        await document.releaseMouseByHex("below", 40);
        assert.equal(selection.begin, 0);
        const cursor = Number(await document.hexView().attribute("data-test-cursor"));
        const cursorRow = (cursor - (cursor % 16)).toString(16).toUpperCase().padStart(8, "0");
        assert.equal(await document.hexRowInView(cursorRow), true);
    });

    suite.test(OpenLocalShell, "a drag held above the Hex view scrolls it up, back in the view it stops, released it selects no more", async (fixture) => {
        const large = "\0".repeat(64 * 1024);
        fixture.writeBytes("data.bin", large);
        const document = await fixture.open("data.bin");
        await document.waitForBytesPerRow(16);
        await document.waitForFirstHexRows(hexRows(large.slice(0, 32), 16));
        const rowsInSight = await document.hexRowElementCount();
        await document.clickHexByte(0);
        await document.press("Control+End");
        await document.waitForHexCursor(large.length - 1);

        await document.pressHexByte(large.length - 1);
        await document.moveHeldMouseByHex("above", 40);
        const selection = await document.waitForHexSelectionBefore(large.length - (rowsInSight + 20) * 16);
        assert.equal(selection.end, large.length);

        // In the view the scrolling stops.
        await document.moveHeldMouseByHex("above", 0);
        await fixture.application.page.nextFrames();
        const scrolled = await document.hexScrollTop();
        await fixture.application.page.nextFrames();
        assert.equal(await document.hexScrollTop(), scrolled);
        const cursor = Number(await document.hexView().attribute("data-test-cursor"));
        const cursorRow = (cursor - (cursor % 16)).toString(16).toUpperCase().padStart(8, "0");
        assert.equal(await document.hexRowInView(cursorRow), true);

        // Released, moves select no more.
        await document.releaseMouseByHex("above", 0);
        const released = await document.hexSelectionText();
        await document.moveMouseToHexByte(cursor - (cursor % 16) + 16 * 3);
        await fixture.application.page.nextFrames();
        assert.equal(await document.hexSelectionText(), released);
    });

    suite.test(OpenLocalShell, "a byte order mark stays through Raw text and back, the document clean", async (fixture) => {
        const document = await fixture.open("bom.txt");
        await document.waitForBarText("encoding", "UTF-8 with BOM");

        await document.switchMode("raw");
        await document.waitForBarText("encoding", "UTF-8 with BOM");
        await document.switchMode("text");
        await document.waitForBarText("encoding", "UTF-8 with BOM");
        await document.waitForDirty(false);
    });

    suite.test(OpenLocalShell, "the mode strip waits while a save or a reload is under way", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");
        await document.recordModeTabDisabled("raw");
        await fixture.saveIntoConflict(document);
        await document.waitForModeDisabled("raw", false);
        assert.equal(await document.modeTabWasDisabled(), true);

        await document.recordModeTabDisabled("raw");
        await document.reload();
        await document.waitForDirty(false);
        await document.waitForModeDisabled("raw", false);
        assert.equal(await document.modeTabWasDisabled(), true);
    });

    suite.test(OpenLocalShell, "in a conflict Raw text takes a reload that Text refuses", async (fixture) => {
        const onDisk = "a\r\nb\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onDisk);
        await fixture.saveIntoConflict(document);

        await document.switchMode("raw");
        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        await document.waitForBarText("new-line-ending", "LF 1 · CRLF 1");
    });

    suite.test(OpenLocalShell, "the line ending menus work after a switch there and back", async (fixture) => {
        const document = await fixture.open("notes.txt");

        await document.switchMode("raw");
        await document.switchMode("text");
        await document.chooseLineEnding("crlf");
        await document.waitForBarText("line-ending", "CRLF");

        await document.switchMode("raw");
        await document.chooseNewLineEnding("cr");
        await document.waitForNewLineEnding("cr");
    });

    suite.test(OpenLocalShell, "Raw text markers follow the lines the editor shows", async (fixture) => {
        const document = await fixture.open("items.txt");

        // Every third line ends in CRLF, LF is the ending for new lines. The markers made at the top reach no further.
        await document.pressInText("Control+End");
        const shown = await document.markersWithLine(mergedMatchCount);
        const crLfLines = shown.lines.filter((line) => line <= mergedMatchCount && (line - 1) % 3 === 0);
        assert.ok(crLfLines.length > 0);
        assert.deepEqual(shown.endings, crLfLines.map((line) => `${line}:CRLF`));
    });

    suite.test(OpenLocalShell, "undoing back to the opened text in Raw text saves the file's bytes again", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // One edit over every line break, saved.
        await document.pressInText("Control+A");
        await document.type("x");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), "x");

        await document.press("Control+Z");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), legacyIni);
    });

    suite.test(OpenLocalShell, "a replace all with more than a thousand matches keeps every line's ending in Raw text", async (fixture) => {
        const document = await fixture.open("items.txt");
        assert.equal(await document.mode(), "raw");

        const replaced = manyItems.replaceAll("item", "entry");
        await document.replaceAll("item", "entry");
        await document.waitForDirty(true);
        await document.press("Escape");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("items.txt"), replaced);

        // Undo and redo of the merged edit replay its endings too.
        await document.press("Control+Z");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("items.txt"), manyItems);
        await document.press("Control+Y");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("items.txt"), replaced);
    });

    suite.test(OpenLocalShell, "one edit over all lines that keeps their number keeps their endings in Raw text", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // Monaco changes the case of a selection in one edit over all its lines.
        await document.pressInText("Control+A");
        await document.runCommand("Transform to Uppercase");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), legacyIni.replace(/[a-z]/g, (letter) => letter.toUpperCase()));
    });

    suite.test(OpenLocalShell, "the ending for new lines in Raw text changes no line and saves on new ones", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        await document.chooseNewLineEnding("crlf");
        await document.waitForNewLineEnding("crlf");
        assert.equal(await document.isDirty(), false);
        await document.typeAtEnd("\nx");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), `${legacyIni}\r\nx`);
    });

    suite.test(OpenLocalShell, "deleting an escaped byte in Raw text saves without it, the bytes around it unchanged", async (fixture) => {
        const document = await fixture.open("legacy.ini");

        // The end of "name = Caf" + 0xE9 on line 2.
        await document.pressInText("Control+Home");
        await document.press("ArrowDown");
        await document.press("End");
        await document.press("Backspace");
        await document.type("e");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), legacyIni.replace("\xE9", "e"));
    });

    suite.test(OpenLocalShell, "a Raw text file with a byte order mark saves without it once the encoding says so", async (fixture) => {
        // The file is listed already; its bytes are read when it opens.
        fixture.writeBytes("legacy.ini", `${byteOrderMark}${legacyIni}`);
        const document = await fixture.open("legacy.ini");
        assert.equal(await document.mode(), "raw");
        await document.waitForBarText("encoding", "UTF-8 with BOM");

        await document.chooseEncoding(false);
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), legacyIni);
    });

    suite.test(OpenLocalShell, "Reload puts the file's bytes into a Raw text document, endings and all", async (fixture) => {
        const onDisk = "first\r\nsecond\rthird\n";
        const document = await fixture.conflicting("legacy.ini", "!", onDisk);
        await fixture.saveIntoConflict(document);

        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        // One each of CRLF, CR and LF: LF is the ending for new lines.
        await document.waitForMarkers(["1:CRLF", "2:CR"], []);
        await document.typeAtEnd("fourth");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.readBytes("legacy.ini"), `${onDisk}fourth`);
    });
});
