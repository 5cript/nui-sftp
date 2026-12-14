import assert from "node:assert/strict";
import {
    answerPasswordPrompt,
    confirmDialog,
    Fixture,
    ftpSession,
    skipOnboarding,
    sshSession,
    Suite,
    trustHostKeys,
} from "../framework/index.ts";
import type {
    Application,
    ConfirmDialog,
    ContainerServer,
    DocumentEditor,
    FileGrid,
    FileTracking,
    FtpServer,
    FtpServerKind,
    Home,
    Session,
    SessionConfiguration,
    SshServer,
} from "../framework/index.ts";

const sessionName = "test server";
const script = "#!/bin/sh\necho hello\n";
/** The close confirm's Discard is the dialog's No. */
const discardAnswer = "no";

/** An application connected to a server of the test, its remote side listing the home with the test files. */
abstract class Connected<Server extends ContainerServer> extends Fixture {
    server!: Server;
    application!: Application;
    fileGrid!: FileGrid;
    fileTracking!: FileTracking;

    protected abstract startServer(): Promise<Server>;

    /** The entry of the session configuration for the server. */
    protected abstract sessionOf(home: Home): SessionConfiguration;

    /** What else the home needs before the application starts on it. */
    protected abstract configure(home: Home): Promise<void> | void;

    /** Connects the session and resolves it once it is open. */
    protected abstract connect(): Promise<Session>;

    override async setup(): Promise<void> {
        this.server = await this.startServer();
        await this.server.writeFile(this.pathOf("deploy.sh"), script);
        await this.server.writeFile(this.pathOf("locked.txt"), script);
        await this.server.changeMode(this.pathOf("locked.txt"), "444");
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = this.sessionOf(home);
        });
        await this.configure(home);
        this.application = await this.startApplication({home});
        const session = await this.connect();
        const fileGrid = await session.fileGrid();
        const fileTracking = await session.fileTracking();
        assert.ok(fileGrid !== null && fileTracking !== null);
        this.fileGrid = fileGrid;
        this.fileTracking = fileTracking;
        await this.fileGrid.waitForRemoteListing();
    }

    pathOf(name: string): string {
        return `${this.server.homeDirectory}/${name}`;
    }

    async read(name: string): Promise<string> {
        return (await this.server.readFile(this.pathOf(name))).toString("utf8");
    }

    /** What the tab of a document of the server says: user@host:/path. */
    captionOf(name: string): string {
        return `${this.server.user}@${this.server.host}:${this.pathOf(name)}`;
    }

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openRemoteInEditor(this.server.homeDirectory, name, this.captionOf(name));
        await document.waitUntilOpen();
        return document;
    }

    get dialog(): ConfirmDialog {
        return confirmDialog(this.application);
    }

    /** Opens a file, types into it and changes the file on the server, so the next save meets a conflict. */
    async conflicting(name: string, typed: string, onServer: string): Promise<DocumentEditor> {
        const document = await this.open(name);
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        await this.server.writeFile(this.pathOf(name), onServer);
        await document.pressSave();
        await document.waitForSaveConflict();
        return document;
    }

    /** Opens the file, types at its end and saves. Resolves once the save went through. */
    async edited(name: string, typed: string): Promise<DocumentEditor> {
        const document = await this.open(name);
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        return document;
    }
}

class ConnectedToServer extends Connected<SshServer> {
    protected override startServer(): Promise<SshServer> {
        return this.startSshServer();
    }

    protected override sessionOf(home: Home): SessionConfiguration {
        return sshSession(home, this.server);
    }

    protected override configure(home: Home): Promise<void> {
        return trustHostKeys(home, this.server);
    }

    protected override connect(): Promise<Session> {
        return this.application.connect();
    }
}

/** Connected to an FTP server of the kind, which asks for the password. */
function connectedToFtpServer(kind: FtpServerKind) {
    return class extends Connected<FtpServer> {
        protected override startServer(): Promise<FtpServer> {
            return this.startFtpServer({kind});
        }

        protected override sessionOf(): SessionConfiguration {
            return ftpSession(this.server);
        }

        protected override configure(): void {}

        protected override async connect(): Promise<Session> {
            const session = await this.application.sessions.beginConnect();
            await answerPasswordPrompt(this.application, this.server.password);
            await session.waitUntilOpen();
            return session;
        }
    };
}

new Suite("Remote editor").define((suite) => {
    suite.test(ConnectedToServer, "a file on the server opens from the context menu, headed by its host, and saves there", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        assert.deepEqual(await document.element.byTestId("document-origin").texts(), [fixture.server.host]);
        assert.equal((await document.pathTooltip())?.split("\n")[0], fixture.captionOf("deploy.sh"));
        assert.equal(await document.element.byTestId("document-unchecked").exists(), false);

        await document.typeAtEnd("# saved");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved`);
    });

    suite.test(ConnectedToServer, "a file deleted on the server is written again on save", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# kept");
        await document.waitForDirty(true);
        await fixture.server.removeFile(fixture.pathOf("deploy.sh"));

        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# kept`);
    });

    suite.test(ConnectedToServer, "a file changed on the server shows the conflict on save, Replace on server uploads the editor's text", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");
        assert.deepEqual(await document.element.byTestId("document-overwrite").texts(), ["Replace on server"]);

        await document.overwrite();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(ConnectedToServer, "Keep server's after a save conflict takes the server's file, the next save goes", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
        assert.deepEqual(await document.element.byTestId("document-reload").texts(), ["Keep server's"]);

        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);

        await document.typeAtEnd("# after keeping");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n# after keeping");
    });

    suite.test(ConnectedToServer, "a write-protected file on the server opens read-only and takes no typing", async (fixture) => {
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.saveButton().exists(), false);

        await document.typeAtEnd("# typed");
        await document.pressSave();
        assert.equal(await document.isDirty(), false);
        assert.equal(await fixture.read("locked.txt"), script);
    });

    suite.test(ConnectedToServer, "the remote menu opens in the editor or externally", async (fixture) => {
        await fixture.fileGrid.openRemoteMenu("deploy.sh");
        const labels = await fixture.fileGrid.menuLabels();
        for (const label of ["Open in Editor", "Open", "Open With", "Open Externally and Watch", "Open Externally With and Watch"])
            assert.ok(labels.includes(label), `the menu lists ${label}: ${labels.join(", ")}`);
        assert.equal(labels.includes("Open and Watch"), false);
    });

    suite.test(ConnectedToServer, "Open Externally and Watch of a file open in the editor is refused with why", async (fixture) => {
        await fixture.open("deploy.sh");

        await fixture.fileGrid.openRemoteMenu("deploy.sh");
        await fixture.fileGrid.chooseMenuEntry("Open Externally and Watch");
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /open in the editor/);
    });

    suite.test(ConnectedToServer, "File Tracking lists the document, Show in Editor brings its tab to the front", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await fixture.fileTracking.documentRow("deploy.sh").waitForCount(1);
        // The file explorer's tab shares the tab area with the document's.
        await fixture.application.page.element(".lm-TabBar-tabLabel", "File Explorer").click();
        assert.doesNotMatch((await document.tab().attribute("class")) ?? "", /lm-mod-current/);

        await fixture.fileTracking.documentAction("deploy.sh", "show-in-editor");
        assert.match((await document.tab().attribute("class")) ?? "", /lm-mod-current/);
    });

    suite.test(ConnectedToServer, "Close in File Tracking asks about unsaved text, then closes the document and its tab", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# typed");
        await document.waitForDirty(true);

        await fixture.fileTracking.documentAction("deploy.sh", "close-document");
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(discardAnswer);
        await document.element.waitForCount(0);
        await fixture.fileTracking.documentRow("deploy.sh").waitForCount(0);
        assert.equal(await fixture.read("deploy.sh"), script);
    });
});

new Suite("Remote editor over FTP").define((suite) => {
    for (const kind of ["vsftpd", "proftpd"] as const) {
        suite.test(connectedToFtpServer(kind), `a file on ${kind} opens in the editor, checked, and saves there`, async (fixture) => {
            const document = await fixture.edited("deploy.sh", "# saved");
            assert.deepEqual(await document.element.byTestId("document-origin").texts(), [fixture.server.host]);
            assert.equal(await document.element.byTestId("document-unchecked").exists(), false);
            assert.equal(await fixture.read("deploy.sh"), `${script}# saved`);
        });
    }

    suite.test(connectedToFtpServer("pyftpdlib"), "a server without MLST and SIZE marks the document unchecked, a save replaces the server's file", async (fixture) => {
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), new RegExp(`${fixture.server.host}.*neither MLST nor SIZE`));
        await fixture.dialog.press("ok");

        const document = await fixture.open("deploy.sh");
        const mark = document.element.byTestId("document-unchecked");
        assert.match((await mark.attribute("title")) ?? "", /without checking for changes made elsewhere/);

        await document.typeAtEnd("# saved");
        await document.waitForDirty(true);
        await fixture.server.writeFile(fixture.pathOf("deploy.sh"), "changed on the server\n");
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved`);
    });
});
