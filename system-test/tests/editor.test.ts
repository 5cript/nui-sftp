import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {defaultLayout, documentEditors, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, DocumentEditor, FileGrid, Home} from "../framework/index.ts";

const sessionName = "workstation";
const script = "#!/bin/sh\necho hello\n";
/** U+2028 and U+2029, which Monaco offers to remove unless told not to. */
const unusualTerminators = "a b c\n";
/** One byte more than the editor opens. */
const tooLargeSize = 10 * 1024 * 1024 + 1;
const tooLargeHeader = "Too Large for the Editor";
const dialogNoButton = 'dialog[open] [id$="_no"]';
/** The close confirm's Save, Discard and Cancel are the dialog's Yes, No and Cancel. */
const dialogSaveButton = 'dialog[open] [id$="_yes"]';
const dialogDiscardButton = dialogNoButton;
const dialogCancelButton = 'dialog[open] [id$="_cancel"]';
const openDialog = "dialog[open]";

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
        this.write("separators.txt", unusualTerminators);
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

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openInEditor(this.home.directory, name);
        await document.waitUntilOpen();
        return document;
    }

    /** Clicks the × of the document's tab and waits for the confirm, resolving its header. */
    async requestCloseAndConfirm(document: DocumentEditor): Promise<string> {
        await document.requestClose();
        await this.application.page.element(openDialog).waitForCount(1);
        return (await this.application.page.element(openDialog).texts())[0];
    }

    async answer(button: string): Promise<void> {
        await this.application.page.element(button).click();
        await this.application.page.element(openDialog).waitForCount(0);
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

    suite.test(OpenLocalShell, "documents open as tabs after the file explorer's, in front", async (fixture) => {
        const deploy = await fixture.open("deploy.sh");
        assert.deepEqual(await deploy.tabAreaLabels(), ["File Explorer", "Command History", "Command Snippets", "deploy.sh"]);
        const notes = await fixture.open("notes.txt");
        assert.deepEqual((await notes.tabAreaLabels()).slice(-2), ["deploy.sh", "notes.txt"]);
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
        await fixture.answer(dialogCancelButton);
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);

        await fixture.requestCloseAndConfirm(document);
        await fixture.answer(dialogDiscardButton);
        await document.element.waitForCount(0);
        assert.equal(fixture.read("deploy.sh"), script);
    });

    suite.test(OpenLocalShell, "Save in the close confirm saves, then the tab closes", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await fixture.requestCloseAndConfirm(document);
        await fixture.answer(dialogSaveButton);
        await document.element.waitForCount(0);
        assert.equal(fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(OpenLocalShell, "a save conflict in the close confirm keeps the tab with its banner", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");

        await fixture.requestCloseAndConfirm(document);
        await fixture.answer(dialogSaveButton);
        await document.waitForSaveConflict();
        assert.equal(await document.isOpen(), true);
        assert.equal(await document.isDirty(), true);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");
    });

    suite.test(OpenLocalShell, "a file changed on disk shows the conflict on save, Overwrite writes the editor's text", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");

        await document.pressSave();
        await document.waitForSaveConflict();
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");

        await document.overwrite();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(OpenLocalShell, "Reload after a save conflict replaces the text with the file's", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on disk\n");
        await document.pressSave();
        await document.waitForSaveConflict();

        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n");

        await document.typeAtEnd("# after the reload");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("deploy.sh"), "changed on disk\n# after the reload");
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
        await fixture.application.page.element("dialog[open]").waitForCount(1);
        assert.match((await fixture.application.page.element("dialog[open]").texts())[0], new RegExp(tooLargeHeader));

        await fixture.application.page.element(dialogNoButton).click();
        assert.equal(await document.isOpen(), false);
    });

    suite.test(OpenLocalShell, "a write-protected file opens read-only and takes no typing", async (fixture) => {
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.saveButton().exists(), false);

        await document.typeAtEnd("# typed");
        await document.pressSave();
        assert.equal(await document.isDirty(), false);
        assert.equal(fixture.read("locked.txt"), script);
    });

    suite.test(OpenLocalShell, "a file with U+2028 and U+2029 opens without a prompt and saves byte for byte", async (fixture) => {
        const document = await fixture.open("separators.txt");

        await document.typeAtEnd("d");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(fixture.read("separators.txt"), `${unusualTerminators}d`);
        assert.equal(await fixture.application.page.element("dialog[open]").count(), 0);
    });
});
