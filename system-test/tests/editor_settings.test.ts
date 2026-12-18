import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, dockTabArea, dockTabAreas, documentEditor, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, Configuration, ConfirmDialog, DockTabArea, DocumentEditor, FileGrid, Home, Session} from "../framework/index.ts";

const sessionName = "workstation";
const mebibyte = 1024 * 1024;
const tooLargeHeader = "Too Large for the Editor";
const fontSizeSetting = "setting-general-general-editor-fontSize";
const hexBytesPerRowSetting = "setting-general-general-editor-hexBytesPerRow";
const sizeLimitSetting = "setting-general-general-editor-sizeLimitMebibytes";
const lineEndingSetting = "setting-general-general-editor-defaultLineEnding";
const documentsToFrontSetting = "setting-general-general-editor-documentsToFront";
const nextToLastDocumentSetting = "setting-general-general-editor-nextToLastDocument";
const doubleClickSetting = "setting-general-general-editor-doubleClickOpensText";
const placementSetting = "setting-general-general-editor-documentPlacement";
/** The backend function that reads a local file for the editor. */
const openDocumentFunction = "DocumentStore::open";
const fileExplorerLabel = "File Explorer";
const twoTerminalsLayout = "two terminals";
/** The backend function that opens a local file in its program; held, so no program starts. */
const openExternallyFunction = "RpcFilesystem::open";
/** The largest file a double click opens in the editor, the window detect() reads. */
const doubleClickLimit = 64 * 1024;
/** Monaco draws the lines of the text in this element, in the font of the editor. */
const monacoLinesSelector = ".monaco-editor .view-lines";

/** An application with a local shell open, the local side of its file explorer lists the home with the test files. */
class OpenLocalShell extends Fixture {
    home!: Home;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;

    /** What else the configuration holds: nothing, unless a fixture says so. */
    protected configure(_configuration: Configuration): void {}

    /** What happens between the start and the connect: nothing, unless a fixture says so. */
    protected beforeConnect(): Promise<void> | void {}

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = shellSession();
            this.configure(configuration);
        });
        fs.writeFileSync(this.pathOf("notes.txt"), "#!/bin/sh\necho hello\n");
        fs.writeFileSync(this.pathOf("single.txt"), "a");
        fs.writeFileSync(this.pathOf("wide.txt"), "a".repeat(doubleClickLimit + 1));
        fs.writeFileSync(this.pathOf("data.bin"), Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 0x0d]));
        // Sparse: only their sizes count.
        this.writeSparse("two.bin", 2 * mebibyte);
        this.writeSparse("eleven.bin", 11 * mebibyte);

        this.application = await this.startApplication({home: this.home});
        await this.beforeConnect();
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
        this.session = session;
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

    /** The document of a file of the home, open or not. */
    document(name: string): DocumentEditor {
        return documentEditor(this.application, path.join(this.home.directory, name));
    }

    /** The tab areas of the dock in the page: where they are and their tab labels. */
    tabAreas(): Promise<DockTabArea[]> {
        return dockTabAreas(this.application);
    }

    /** The tab area with the tab labelled so. */
    async tabArea(label: string): Promise<DockTabArea> {
        const area = await dockTabArea(this.application, label);
        assert.ok(area, `a tab area holds ${label}`);
        return area;
    }

    /**
     * The tab area of the terminal: the one without the File Explorer and without the tabs labelled so. A local shell's
     * terminal is named after its shell once it runs.
     */
    async terminalArea(...without: string[]): Promise<DockTabArea> {
        const areas = (await this.tabAreas()).filter((area) =>
            ![fileExplorerLabel, ...without].some((label) => area.labels.includes(label)));
        assert.equal(areas.length, 1, "one tab area holds the terminal");
        return areas[0]!;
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

/** OpenLocalShell with a layout of two terminals: one on the left, one above the File Explorer on the right. */
class TwoTerminals extends OpenLocalShell {
    protected override configure(configuration: Configuration): void {
        const tabArea = (widget: string) => ({type: "tab-area", widgets: [widget], currentIndex: 0});
        configuration.sessionLayouts.shell[twoTerminalsLayout] = {
            main: {
                type: "split-area",
                orientation: "horizontal",
                sizes: [0.5, 0.5],
                children: [
                    tabArea("terminal"),
                    {type: "split-area", orientation: "vertical", sizes: [0.5, 0.5], children: [tabArea("terminal"), tabArea("file-explorer")]},
                ],
            },
        };
    }

    protected override async beforeConnect(): Promise<void> {
        await this.application.layouts.select(twoTerminalsLayout);
    }
}

new Suite("Editor settings").define((suite) => {
    suite.test(OpenLocalShell, "a changed setting applies to open documents and survives a restart", async (fixture) => {
        const text = await fixture.open("notes.txt");
        const hex = await fixture.open("data.bin");
        await hex.waitForBytesPerRow(16);
        await text.element.element(monacoLinesSelector).waitForStyle("font-size", "14px");

        // One save each, at font size 14 the tab shows 16 bytes per row unless the setting says 8.
        await fixture.changeSettings(() => fixture.application.settings.choose(hexBytesPerRowSetting, "8"));
        await hex.waitForBytesPerRow(8);
        await fixture.changeSettings(() => fixture.application.settings.enter(fontSizeSetting, "20"));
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

    suite.test(OpenLocalShell, "a split below the terminal takes the first document, the next ones join it", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("Terminal", "SplitBelow"));
        await fixture.application.settings.open();
        assert.equal(await fixture.application.settings.placementText(), "In a split below the terminal used last");
        await fixture.application.settings.close();
        assert.deepEqual(fixture.home.readConfiguration().editorOptions.documentPlacement, {anchor: "Terminal", action: "SplitBelow"});

        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["notes.txt"]);
        // The terminal of a local shell is titled after the shell: it is the area above the documents.
        const documents = await fixture.tabArea("notes.txt");
        const above = (await fixture.tabAreas()).filter((area) => area.left === documents.left && area.top < documents.top);
        assert.equal(above.length, 1);
        assert.equal(above[0].labels.includes("File Explorer"), false);

        const single = await fixture.open("single.txt");
        assert.deepEqual(await single.tabAreaLabels(), ["notes.txt", "single.txt"]);
        await single.waitUntilShown();
    });

    suite.test(OpenLocalShell, "each split direction makes its own area, a changed placement a new one", async (fixture) => {
        const {settings} = fixture.application;
        await fixture.changeSettings(() => settings.placeDocuments("Terminal", "SplitAbove"));
        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["notes.txt"]);
        const above = await fixture.tabArea("notes.txt");
        const terminal = await fixture.terminalArea("notes.txt");
        assert.equal(above.left, terminal.left);
        assert.ok(above.top < terminal.top, "the documents are above the terminal");

        await fixture.changeSettings(() => settings.placeDocuments("FileExplorer", "SplitLeft"));
        const single = await fixture.open("single.txt");
        assert.deepEqual(await single.tabAreaLabels(), ["single.txt"]);
        assert.ok((await fixture.tabArea("single.txt")).left < (await fixture.tabArea(fileExplorerLabel)).left);

        await fixture.changeSettings(() => settings.placeDocuments("FileExplorer", "SplitRight"));
        const data = await fixture.open("data.bin");
        assert.deepEqual(await data.tabAreaLabels(), ["data.bin"]);
        assert.ok((await fixture.tabArea("data.bin")).left > (await fixture.tabArea(fileExplorerLabel)).left);

        // Back to the first placement: the area it made takes the next document.
        await fixture.changeSettings(() => settings.placeDocuments("Terminal", "SplitAbove"));
        const wide = await fixture.open("wide.txt");
        assert.deepEqual(await wide.tabAreaLabels(), ["notes.txt", "wide.txt"]);
    });

    suite.test(OpenLocalShell, "a layout without the chosen tab opens documents next to the File Explorer", async (fixture) => {
        // A local shell's layout has no File Tracking.
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("FileTracking", "SplitBelow"));

        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["notes.txt"]);
        const explorer = await fixture.tabArea("File Explorer");
        const documents = await fixture.tabArea("notes.txt");
        assert.equal(documents.left, explorer.left);
        assert.ok(documents.top > explorer.top, "the documents are below the File Explorer");
    });

    suite.test(OpenLocalShell, "a layout without the File Explorer and the chosen tab still opens documents", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("FileTracking", "SplitBelow"));
        const reads = await fixture.application.page.holdBackendCalls(openDocumentFunction);
        const notes = await fixture.fileGrid.openInEditor(fixture.home.directory, "notes.txt");
        await reads.waitForHeld(1);

        await fixture.application.page.element(".lm-TabBar-tabLabel", fileExplorerLabel).click();
        await fixture.application.page.press("Control+w");
        await fixture.fileGrid.element.waitForCount(0);
        await reads.release();

        await notes.waitUntilOpen();
        await notes.waitUntilShown();
    });

    suite.test(OpenLocalShell, "next to the document used last, behind with Bring to Front off", async (fixture) => {
        const {settings} = fixture.application;
        // Next to the terminal, the default; its label is the shell's.
        const notes = await fixture.open("notes.txt");
        assert.deepEqual((await notes.tabAreaLabels()).slice(1), ["notes.txt"]);
        assert.equal((await notes.tabAreaLabels()).includes(fileExplorerLabel), false);
        await fixture.changeSettings(() => settings.placeDocuments("FileExplorer", "Tab"));
        const single = await fixture.open("single.txt");
        assert.ok((await single.tabAreaLabels()).includes(fileExplorerLabel));

        // Neither the picture, a split above the terminal, nor single.txt, opened last, decides.
        await fixture.changeSettings(() => settings.placeDocuments("Terminal", "SplitAbove"));
        await fixture.changeSettings(() => settings.toggle(nextToLastDocumentSetting));
        assert.equal(fixture.home.readConfiguration().editorOptions.nextToLastDocument, true);
        await notes.tab().click();
        const wide = await fixture.open("wide.txt");
        assert.deepEqual((await wide.tabAreaLabels()).slice(1), ["notes.txt", "wide.txt"]);

        await fixture.changeSettings(() => settings.toggle(documentsToFrontSetting));
        assert.equal(fixture.home.readConfiguration().editorOptions.documentsToFront, false);
        const data = await fixture.open("data.bin");
        assert.deepEqual((await data.tabAreaLabels()).slice(-2), ["wide.txt", "data.bin"]);
        assert.doesNotMatch((await data.tab().attribute("class")) ?? "", /lm-mod-current/);
        await wide.waitUntilShown();
    });

    suite.test(TwoTerminals, "a document opens next to the terminal worked in last", async (fixture) => {
        const terminals = await fixture.session.terminals();
        assert.equal(terminals.length, 2);

        await terminals[1]!.element.click();
        await fixture.application.page.insertText("echo second");
        const notes = await fixture.open("notes.txt");
        await terminals[0]!.element.click();
        await fixture.application.page.insertText("echo first");
        const single = await fixture.open("single.txt");

        // Each next to one terminal: the first terminal for both would put them into one area.
        assert.equal((await notes.tabAreaLabels()).length, 2);
        assert.equal((await single.tabAreaLabels()).length, 2);
        assert.notDeepEqual(await fixture.tabArea("notes.txt"), await fixture.tabArea("single.txt"));
    });

    suite.test(OpenLocalShell, "a stored placement shows after a restart, the reset brings the default back", async (fixture) => {
        const {settings} = fixture.application;
        await fixture.changeSettings(() => settings.placeDocuments("CommandSnippets", "SplitLeft"));
        await fixture.application.restart();

        await fixture.changeSettings(async () => {
            assert.equal(await settings.placementText(), "In a split left of Command Snippets");
            assert.deepEqual(await settings.placementAnchors(), ["Terminal", "OperationQueue", "CommandSnippets"]);
            assert.deepEqual(await settings.chosenPlacementZone(), {anchor: "CommandSnippets", action: "SplitLeft"});
            await settings.reset(placementSetting);
        });
        assert.deepEqual(fixture.home.readConfiguration().editorOptions.documentPlacement, {anchor: "Terminal", action: "Tab"});
        await settings.open();
        assert.equal(await settings.placementText(), "As a tab next to the terminal used last");
        assert.deepEqual(await settings.chosenPlacementZone(), {anchor: "Terminal", action: "Tab"});
        await settings.close();
    });

    suite.test(OpenLocalShell, "a double click opens a small text file in the editor, a binary or larger one externally", async (fixture) => {
        const opened = await fixture.application.page.holdBackendCalls(openExternallyFunction);

        await fixture.fileGrid.doubleClickLocal("notes.txt");
        const notes = fixture.document("notes.txt");
        await notes.waitUntilOpen();
        await notes.waitUntilShown();

        await fixture.fileGrid.doubleClickLocal("data.bin");
        await opened.waitForHeld(1);
        await fixture.fileGrid.doubleClickLocal("wide.txt");
        await opened.waitForHeld(2);
        const [binary, larger] = (await opened.heldArguments()).map((call) => JSON.stringify(call));
        assert.match(binary ?? "", /data\.bin/);
        assert.match(larger ?? "", /wide\.txt/);
        assert.equal(await fixture.document("data.bin").isOpen(), false);
        assert.equal(await fixture.document("wide.txt").isOpen(), false);
    });

    suite.test(OpenLocalShell, "two double clicks on a file before it was read open one tab", async (fixture) => {
        const reads = await fixture.application.page.holdBackendCalls(openDocumentFunction);
        await fixture.fileGrid.doubleClickLocal("notes.txt");
        await reads.waitForHeld(1);
        await fixture.fileGrid.doubleClickLocal("notes.txt");
        // Calls are held in their order: a read of the second double click would come before this one.
        await fixture.fileGrid.doubleClickLocal("single.txt");
        await reads.waitForHeld(2);
        const held = (await reads.heldArguments()).map((call) => JSON.stringify(call));
        assert.equal(held.length, 2);
        assert.match(held[1] ?? "", /single\.txt/);

        await reads.release();
        await fixture.document("notes.txt").waitUntilOpen();
        await fixture.document("single.txt").waitUntilOpen();
        const labels = (await fixture.tabAreas()).flatMap((area) => area.labels);
        assert.equal(labels.filter((label) => label === "notes.txt").length, 1);
    });

    suite.test(OpenLocalShell, "with the double click setting off a text file opens externally", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.toggle(doubleClickSetting));
        assert.equal(fixture.home.readConfiguration().editorOptions.doubleClickOpensText, false);
        const opened = await fixture.application.page.holdBackendCalls(openExternallyFunction);

        await fixture.fileGrid.doubleClickLocal("notes.txt");
        await opened.waitForHeld(1);
        assert.equal(await fixture.document("notes.txt").isOpen(), false);
    });
});
