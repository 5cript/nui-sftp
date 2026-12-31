import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {confirmDialog, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, ConfirmDialog, DocumentEditor, Home, Session} from "../framework/index.ts";

const sessionName = "workstation";
const script = "#!/bin/sh\necho hello\n";
/** The close confirm's Save and Discard are the dialog's Yes and No. */
const saveAnswer = "yes";
const discardAnswer = "no";

/** What the application logs when the window asks to close, counted from 1. */
function closeRequestLine(request: number): string {
    return `The window asks to close (request ${request})`;
}

/** What the confirm asks about a document with unsaved changes. */
function unsavedQuestion(name: string): string {
    return `Save Changes to '${name}'?`;
}

/** An application with two local shells open, the second one shown. */
class TwoLocalShells extends Fixture {
    home!: Home;
    application!: Application;
    first!: Session;
    second!: Session;

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = shellSession();
        });
        for (const name of ["deploy.sh", "notes.txt", "readme.txt"])
            fs.writeFileSync(this.pathOf(name), script);
        this.application = await this.startApplication({home: this.home});
        this.first = await this.application.connect();
        this.second = await this.application.connect();
    }

    pathOf(name: string): string {
        return path.join(this.home.directory, name);
    }

    read(name: string): string {
        return fs.readFileSync(this.pathOf(name), "utf8");
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    /** Opens the file in the session, after bringing it to the front, and types at its end. */
    async typedInto(session: Session, name: string, typed: string): Promise<DocumentEditor> {
        await session.select();
        const fileGrid = await session.fileGrid();
        assert.notEqual(fileGrid, null);
        const document = await fileGrid!.openInEditor(this.home.directory, name);
        await document.waitUntilOpen();
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        return document;
    }

    /** Asks the window to close and waits for the confirm about the document's file. */
    async requestCloseAndWaitForQuestion(name: string): Promise<void> {
        await this.application.requestClose();
        await this.waitForQuestion(name);
    }

    async waitForQuestion(name: string): Promise<void> {
        await this.dialog.waitUntilOpen();
        assert.ok((await this.dialog.text()).includes(unsavedQuestion(name)));
    }
}

new Suite("App close").define((suite) => {
    suite.test(TwoLocalShells, "closing the window without unsaved documents ends the app at once", async (fixture) => {
        const document = await fixture.typedInto(fixture.first, "deploy.sh", "# saved");
        await document.pressSaveAndWait();

        assert.equal(await fixture.application.exitThrough(() => fixture.application.requestClose()), 0);
    });

    suite.test(TwoLocalShells, "closing the window asks about each unsaved document, its session in front, Discard for all ends the app", async (fixture) => {
        const deploy = await fixture.typedInto(fixture.first, "deploy.sh", "# discarded");
        const notes = await fixture.typedInto(fixture.second, "notes.txt", "# discarded too");
        await fixture.first.select();

        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        assert.equal(await fixture.first.isSelected(), true);
        assert.equal(await deploy.isShown(), true);
        await fixture.dialog.press(discardAnswer);
        await fixture.waitForQuestion("notes.txt");
        assert.equal(await fixture.second.isSelected(), true);
        assert.equal(await notes.isShown(), true);

        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(discardAnswer)), 0);
        assert.equal(fixture.read("deploy.sh"), script);
        assert.equal(fixture.read("notes.txt"), script);
    });

    suite.test(TwoLocalShells, "Save in the close confirm saves before the app ends", async (fixture) => {
        await fixture.typedInto(fixture.first, "deploy.sh", "# saved on close");
        await fixture.typedInto(fixture.second, "notes.txt", "# discarded");

        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        await fixture.dialog.press(saveAnswer);
        await fixture.waitForQuestion("notes.txt");

        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(discardAnswer)), 0);
        assert.equal(fixture.read("deploy.sh"), `${script}# saved on close`);
        assert.equal(fixture.read("notes.txt"), script);
    });

    suite.test(TwoLocalShells, "Cancel keeps the app running with the text, the next close asks again", async (fixture) => {
        const deploy = await fixture.typedInto(fixture.first, "deploy.sh", "# first");
        const notes = await fixture.typedInto(fixture.second, "notes.txt", "# second");

        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        await fixture.dialog.press(discardAnswer);
        await fixture.waitForQuestion("notes.txt");
        await fixture.dialog.press("cancel");

        assert.equal(fixture.application.running, true);
        assert.equal(await deploy.isDirty(), true);
        assert.equal(await notes.isDirty(), true);
        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        await fixture.dialog.press("cancel");
        assert.equal(fixture.application.running, true);
    });

    suite.test(TwoLocalShells, "each question over an editor wants its key held, also the second one", async (fixture) => {
        await fixture.typedInto(fixture.first, "deploy.sh", "# discarded");
        const notes = await fixture.typedInto(fixture.second, "notes.txt", "# not saved");

        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        await fixture.dialog.focus(discardAnswer);
        await fixture.dialog.holdToAnswer("Enter");
        await fixture.waitForQuestion("notes.txt");
        await fixture.dialog.waitForFocus(saveAnswer);
        assert.ok(await fixture.dialog.staysAfterShort("Enter"));

        await fixture.dialog.holdToClose("Escape");
        assert.equal(fixture.application.running, true);
        assert.equal(await notes.isDirty(), true);
        assert.equal(fixture.read("notes.txt"), script);
    });

    suite.test(TwoLocalShells, "a question over a terminal wants its key held", async (fixture) => {
        await fixture.typedInto(fixture.first, "notes.txt", "# not saved");
        await fixture.second.select();
        const [terminal] = await fixture.second.terminals();
        await terminal!.element.click();

        await fixture.requestCloseAndWaitForQuestion("notes.txt");
        assert.ok(await fixture.dialog.staysAfterShort("Enter"));
        await fixture.dialog.holdToClose("Escape");
        assert.equal(fixture.application.running, true);
        assert.equal(fixture.read("notes.txt"), script);
    });

    suite.test(TwoLocalShells, "a second close while the question is open asks nothing more", async (fixture) => {
        const document = await fixture.typedInto(fixture.first, "deploy.sh", "# kept");

        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        const asked = await fixture.dialog.question();
        await fixture.application.requestClose();
        await fixture.application.waitForOutput(closeRequestLine(2));

        assert.equal(await fixture.dialog.question(), asked);
        await fixture.dialog.press("cancel");
        assert.equal(fixture.application.running, true);
        assert.equal(await document.isDirty(), true);
    });

    suite.test(TwoLocalShells, "a session's close that asks keeps the window's close from asking", async (fixture) => {
        const document = await fixture.typedInto(fixture.first, "deploy.sh", "# kept");

        await fixture.first.requestEnd();
        await fixture.waitForQuestion("deploy.sh");
        const asked = await fixture.dialog.question();
        await fixture.application.requestClose();
        await fixture.application.waitForOutput(closeRequestLine(1));

        assert.equal(await fixture.dialog.question(), asked);
        await fixture.dialog.press("cancel");
        assert.equal(fixture.application.running, true);
        assert.equal(await fixture.first.exists(), true);
        assert.equal(await document.isDirty(), true);
        // Only a close of its own asks.
        await fixture.requestCloseAndWaitForQuestion("deploy.sh");
        await fixture.dialog.press("cancel");
    });

    suite.test(TwoLocalShells, "the window's close asks nothing about the documents of a session that closes", async (fixture) => {
        await fixture.typedInto(fixture.first, "deploy.sh", "# discarded");

        await fixture.first.requestEnd();
        await fixture.waitForQuestion("deploy.sh");
        await fixture.dialog.press(discardAnswer);

        assert.equal(await fixture.application.exitThrough(() => fixture.application.requestClose()), 0);
        assert.equal(fixture.read("deploy.sh"), script);
    });
});
