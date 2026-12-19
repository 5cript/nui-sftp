import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {
    answerPasswordPrompt,
    confirmDialog,
    dockTabArea,
    documentEditor,
    Fixture,
    ftpSession,
    saveProgressDialog,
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
    Relay,
    SaveProgressDialog,
    Session,
    SessionConfiguration,
    SshServer,
} from "../framework/index.ts";

const sessionName = "test server";
const script = "#!/bin/sh\necho hello\n";
/** The close confirm's Save and Discard are the dialog's Yes and No. */
const saveAnswer = "yes";
const discardAnswer = "no";

/** What the confirm asks about a document with unsaved changes. */
/** The question of the window's close for saves that cannot reach their server. */
const keepLocalCopyQuestion = "Server Not Reachable";

/** A backup of a document as the app keeps it on disk. */
interface KeptBackup {
    facts: {path: string; mode: string; server: {host: string}};
    content: string;
    contentName: string;
}

function unsavedQuestion(name: string): string {
    return `Save Changes to '${name}'?`;
}

/** An application connected to a server of the test, its remote side listing the home with the test files. */
abstract class Connected<Server extends ContainerServer> extends Fixture {
    home!: Home;
    server!: Server;
    application!: Application;
    session!: Session;
    fileGrid!: FileGrid;
    fileTracking!: FileTracking;

    protected abstract startServer(): Promise<Server>;

    /** The entry of the session configuration for the server. */
    protected abstract sessionOf(home: Home): SessionConfiguration;

    /** What else the home needs before the application starts on it: nothing, unless a fixture says so. */
    protected configure(_home: Home): Promise<void> | void {}

    /** Connects the session and resolves it once it is open. */
    protected abstract connect(): Promise<Session>;

    override async setup(): Promise<void> {
        this.server = await this.startServer();
        await this.server.writeFile(this.pathOf("deploy.sh"), script);
        await this.server.writeFile(this.pathOf("notes.txt"), script);
        await this.server.writeFile(this.pathOf("locked.txt"), script);
        await this.server.writeFile(this.pathOf("data.bin"), Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 0x0d]));
        await this.server.changeMode(this.pathOf("locked.txt"), "444");
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = this.sessionOf(home);
        });
        this.home = home;
        await this.configure(home);
        this.application = await this.startApplication({home});
        this.session = await this.connect();
        const fileGrid = await this.session.fileGrid();
        const fileTracking = await this.session.fileTracking();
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

    /** The host the session connects to, which the documents of the server are named after. */
    protected get connectedHost(): string {
        return this.server.host;
    }

    /** What the tab of a document of the server says: user@host:/path. */
    captionOf(name: string): string {
        return `${this.server.user}@${this.connectedHost}:${this.pathOf(name)}`;
    }

    async open(name: string): Promise<DocumentEditor> {
        const document = await this.fileGrid.openRemoteInEditor(this.server.homeDirectory, name, this.captionOf(name));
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

    get saveProgress(): SaveProgressDialog {
        return saveProgressDialog(this.application);
    }

    /** The local backups of documents the application kept, oldest first. */
    backups(): KeptBackup[] {
        const root = path.join(this.home.applicationStateDirectory, "document-backups");
        if (!fs.existsSync(root))
            return [];
        return fs
            .readdirSync(root)
            .filter((name) => !name.startsWith("."))
            .map((name) => {
                const directory = path.join(root, name);
                const facts = JSON.parse(fs.readFileSync(path.join(directory, "backup.json"), "utf8"));
                const contentName = fs.readdirSync(directory).find((entry) => entry !== "backup.json") ?? "";
                return {facts, content: fs.readFileSync(path.join(directory, contentName), "utf8"), contentName};
            });
    }

    /** Closes the window and answers Save for @p name, the only document asked about: the save progress shows then. */
    async savedOnClose(name: string): Promise<void> {
        await this.application.requestClose();
        await this.dialog.waitUntilOpen();
        assert.ok((await this.dialog.text()).includes(unsavedQuestion(name)));
        await this.dialog.press(saveAnswer);
        await this.saveProgress.waitUntilOpen();
    }

    /** Opens the file and types at its end, the document is unsaved then. */
    async typedInto(name: string, typed: string): Promise<DocumentEditor> {
        const document = await this.open(name);
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        return document;
    }

    /** Opens a file, types into it and changes the file on the server, so the next save meets a conflict. */
    async conflicting(name: string, typed: string, onServer: string): Promise<DocumentEditor> {
        const document = await this.typedInto(name, typed);
        await this.server.writeFile(this.pathOf(name), onServer);
        await document.pressSave();
        await document.waitForSaveConflict();
        return document;
    }

    /** Opens the file, types at its end and saves. Resolves once the save went through. */
    async edited(name: string, typed: string): Promise<DocumentEditor> {
        const document = await this.typedInto(name, typed);
        await document.pressSave();
        await document.waitForDirty(false);
        return document;
    }
}

class ConnectedToSshServer extends Connected<SshServer> {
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

/** Connected to the SSH server through a relay, which takes the server away when the test holds and drops it. */
class ConnectedThroughRelay extends ConnectedToSshServer {
    relay!: Relay;

    protected override async startServer(): Promise<SshServer> {
        const server = await this.startSshServer();
        this.relay = await this.startRelay(server);
        return server;
    }

    protected override sessionOf(home: Home): SessionConfiguration {
        return sshSession(home, this.server, this.relay);
    }

    protected override configure(home: Home): Promise<void> {
        return trustHostKeys(home, this.server, this.relay);
    }

    protected override get connectedHost(): string {
        return this.relay.host;
    }

    /** Takes the server away from the session and resolves once the session noticed. */
    async loseServer(): Promise<void> {
        this.relay.hold();
        this.relay.drop();
        await this.session.waitForConnectionLoss();
    }

    /** Types into @p name, takes the server away and ends the app with Keep a Local Copy and Quit of the window's close. */
    async keptLocallyAtClose(name: string, typed: string): Promise<void> {
        const document = await this.typedInto(name, typed);
        await this.loseServer();
        await document.waitForConnectionBanner("not-connected");
        await this.application.requestClose();
        await this.dialog.waitUntilOpen();
        await this.dialog.press(saveAnswer);
        assert.equal(await this.application.exitThrough(() => this.dialog.pressWithoutWaiting("yes")), 0);
    }

    /** Starts the app again with the server back, connects the session and resolves the document of @p name. */
    async restartedWith(name: string): Promise<DocumentEditor> {
        this.relay.release();
        await this.application.start();
        this.session = await this.application.connect();
        const fileTracking = await this.session.fileTracking();
        assert.ok(fileTracking !== null);
        this.fileTracking = fileTracking;
        return documentEditor(this.application, this.pathOf(name), this.captionOf(name));
    }

    /** Starts to reconnect the session that lost its server. Its connect waits at the relay until finishReconnect(). */
    async beginReconnect(): Promise<void> {
        const connections = this.relay.connectionCount;
        await this.session.reconnect();
        await this.relay.waitForConnections(connections + 1);
    }

    /** Lets the reconnect through and resolves once the session that replaces the lost one is open. */
    async finishReconnect(): Promise<void> {
        const lost = this.session;
        this.relay.release();
        await lost.waitUntilGone();
        const [session] = await this.application.sessions.list();
        assert.ok(session !== undefined, "a session replaces the lost one");
        await session.waitUntilOpen();
        this.session = session;
        const fileGrid = await session.fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
    }
}

const secondSessionName = "test server through a second relay";

/** A second session on the server through a relay of its own, so each session can lose the server on its own. */
class ConnectedThroughTwoRelays extends ConnectedThroughRelay {
    secondRelay!: Relay;
    secondFileGrid!: FileGrid;

    protected override async startServer(): Promise<SshServer> {
        const server = await super.startServer();
        this.secondRelay = await this.startRelay(server);
        return server;
    }

    protected override async configure(home: Home): Promise<void> {
        await super.configure(home);
        home.editConfiguration((configuration) => {
            configuration.sessions[secondSessionName] = sshSession(home, this.server, this.secondRelay);
        });
        await trustHostKeys(home, this.server, this.secondRelay);
    }

    protected override async connect(): Promise<Session> {
        await this.application.sessionConfigurations.select(sessionName);
        return this.application.connect();
    }

    override async setup(): Promise<void> {
        await super.setup();
        await this.application.sessionConfigurations.select(secondSessionName);
        const second = await this.application.connect();
        const fileGrid = await second.fileGrid();
        assert.ok(fileGrid !== null);
        this.secondFileGrid = fileGrid;
        await fileGrid.waitForRemoteListing();
    }

    /** Opens the file in the second session and types at its end. */
    async typedIntoSecond(name: string, typed: string): Promise<DocumentEditor> {
        const caption = `${this.server.user}@${this.secondRelay.host}:${this.pathOf(name)}`;
        const document = await this.secondFileGrid.openRemoteInEditor(this.server.homeDirectory, name, caption);
        await document.waitUntilOpen();
        await document.typeAtEnd(typed);
        await document.waitForDirty(true);
        return document;
    }
}

/** One byte more than the editor opens. */
const tooLargeSize = 10 * 1024 * 1024 + 1;

/** Its home also has link.sh, a relative link to deploy.sh, and big.txt, too large for the editor. */
class ConnectedWithLinkAndBigFile extends ConnectedToSshServer {
    protected override async configure(home: Home): Promise<void> {
        await super.configure(home);
        await this.server.run(["ln", "-s", "deploy.sh", this.pathOf("link.sh")]);
        await this.server.run(["truncate", "-s", String(tooLargeSize), this.pathOf("big.txt")]);
    }
}

/** A file that the upload limit of ConnectedToLimitedSshServer takes seconds to save. */
const largeText = Array.from({length: 24000}, (_, index) => `line ${index}\n`).join("");

/** Connected to the SSH server with an upload limit, its home has a large file whose save takes seconds. */
class ConnectedToLimitedSshServer extends ConnectedToSshServer {
    protected override sessionOf(home: Home): SessionConfiguration {
        return {...sshSession(home, this.server), queueOptions: {transferLimitEnabled: true, uploadLimitKibibytesPerSecond: 48}};
    }

    protected override async configure(home: Home): Promise<void> {
        await super.configure(home);
        await this.server.writeFile(this.pathOf("large.txt"), largeText);
    }
}

/** Like ConnectedToLimitedSshServer, slower: a save of the large file takes about 15 s, room for the steps of a test. */
class ConnectedToSlowSshServer extends ConnectedToLimitedSshServer {
    protected override sessionOf(home: Home): SessionConfiguration {
        return {...sshSession(home, this.server), queueOptions: {transferLimitEnabled: true, uploadLimitKibibytesPerSecond: 16}};
    }
}

/** Long enough for a save of the large file on the slow server. */
const slowSave = {timeoutMilliseconds: 40_000};

/** Connected to an FTP server of the kind, which asks for the password. */
function connectedToFtpServer(kind: FtpServerKind) {
    return class extends Connected<FtpServer> {
        protected override startServer(): Promise<FtpServer> {
            return this.startFtpServer({kind});
        }

        protected override sessionOf(): SessionConfiguration {
            return ftpSession(this.server);
        }

        protected override async connect(): Promise<Session> {
            const session = await this.application.sessions.beginConnect();
            await answerPasswordPrompt(this.application, this.server.password);
            await session.waitUntilOpen();
            return session;
        }
    };
}

new Suite("Remote editor").define((suite) => {
    suite.test(ConnectedToSshServer, "a file on the server opens from the context menu, headed by its host, and saves there", async (fixture) => {
        const document = await fixture.edited("deploy.sh", "# saved");
        assert.deepEqual(await document.element.byTestId("document-origin").texts(), [fixture.server.host]);
        assert.equal((await document.pathTooltip())?.split("\n")[0], fixture.captionOf("deploy.sh"));
        assert.equal(await document.element.byTestId("document-unchecked").exists(), false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved`);
    });

    suite.test(ConnectedToSshServer, "Save as on the server takes a name in the file's folder and saves there from then on", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# moved");

        await document.pressSaveAs();
        assert.equal(await document.saveAsPathField(), fixture.pathOf("deploy.sh"));
        assert.equal(await document.saveAsPathLabel(), "The path on the server, or a name in the same folder:");
        await document.enterSaveAsPath("copy.sh");

        const moved = document.movedTo(fixture.pathOf("copy.sh"), fixture.captionOf("copy.sh"));
        await moved.waitUntilOpen();
        await moved.waitForDirty(false);
        assert.equal(await fixture.read("copy.sh"), `${script}# moved`);
        assert.equal(await fixture.read("deploy.sh"), script, "the old file stays as it was");
        assert.equal(await moved.shownPath(), fixture.pathOf("copy.sh"));
        await moved.tab().waitForCount(1);
        await fixture.fileGrid.remoteItem("copy.sh").waitForCount(1);

        await moved.typeAtEnd(" again");
        await moved.pressSave();
        await moved.waitForDirty(false);
        assert.equal(await fixture.read("copy.sh"), `${script}# moved again`);
        assert.equal(await fixture.read("deploy.sh"), script);
    });

    suite.test(ConnectedToSshServer, "Save as onto a file on the server asks first, No keeps both, Yes replaces it", async (fixture) => {
        await fixture.server.writeFile(fixture.pathOf("other.sh"), "other\n");
        const document = await fixture.typedInto("deploy.sh", "# mine");

        await document.chooseSaveAs();
        await document.enterSaveAsPath(fixture.pathOf("other.sh"));
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /Replace 'other\.sh'\?/);
        await fixture.dialog.press("no");
        await fixture.dialog.waitUntilClosed();
        assert.equal(await fixture.read("other.sh"), "other\n");
        assert.equal(await document.isDirty(), true);
        assert.equal(await document.shownPath(), fixture.pathOf("deploy.sh"));

        await document.chooseSaveAs();
        await document.enterSaveAsPath(fixture.pathOf("other.sh"));
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press("yes");
        const moved = document.movedTo(fixture.pathOf("other.sh"), fixture.captionOf("other.sh"));
        await moved.waitUntilOpen();
        await moved.waitForDirty(false);
        assert.equal(await fixture.read("other.sh"), `${script}# mine`);
        assert.equal(await fixture.read("deploy.sh"), script);
    });

    suite.test(ConnectedToSshServer, "Save As in the conflict banner keeps the editor's text in another file", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# mine", "theirs\n");

        await document.element.byTestId("document-banner-save-as").click();
        await document.enterSaveAsPath("mine.sh");

        const moved = document.movedTo(fixture.pathOf("mine.sh"), fixture.captionOf("mine.sh"));
        await moved.waitUntilOpen();
        await moved.waitForDirty(false);
        assert.equal(await fixture.read("mine.sh"), `${script}# mine`);
        assert.equal(await fixture.read("deploy.sh"), "theirs\n");
        assert.equal(await moved.element.byTestId("document-save-conflict").exists(), false);
    });

    suite.test(ConnectedToSshServer, "a file deleted on the server is written again on save", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await document.typeAtEnd("# kept");
        await document.waitForDirty(true);
        await fixture.server.removeFile(fixture.pathOf("deploy.sh"));

        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# kept`);
    });

    suite.test(ConnectedToSshServer, "a file changed on the server shows the conflict on save, Replace on server uploads the editor's text", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");
        assert.deepEqual(await document.element.byTestId("document-overwrite").texts(), ["Replace on server"]);

        await document.overwrite();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# typed`);
    });

    suite.test(ConnectedToSshServer, "Keep server's after a save conflict takes the server's file, the next save goes", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
        assert.deepEqual(await document.element.byTestId("document-reload").texts(), ["Keep server's"]);

        await document.reload();
        await document.waitForDirty(false);
        assert.equal(await document.hasSaveConflict(), false);

        await document.typeAtEnd("# after keeping");
        await document.waitForDirty(true);
        await document.pressSave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n# after keeping");
    });

    suite.test(ConnectedToSshServer, "a write-protected file on the server opens read-only and takes no typing", async (fixture) => {
        const document = await fixture.open("locked.txt");
        assert.equal(await document.isReadOnly(), true);
        assert.equal(await document.saveButton().exists(), false);

        await document.typeAtEnd("# typed");
        await document.waitForReadOnlyRefusal();
        assert.equal(await document.shownText(), script);
        assert.equal(await document.isDirty(), false);
    });

    suite.test(ConnectedToSshServer, "the remote menu opens in the editor or externally", async (fixture) => {
        await fixture.fileGrid.openRemoteMenu("deploy.sh");
        const labels = await fixture.fileGrid.menuLabels();
        for (const label of ["Open in Editor", "Open", "Open With", "Open Externally and Watch", "Open Externally With and Watch"])
            assert.ok(labels.includes(label), `the menu lists ${label}: ${labels.join(", ")}`);
        assert.equal(labels.includes("Open and Watch"), false);
    });

    suite.test(ConnectedToSshServer, "Open Externally and Watch of a file open in the editor is refused with why", async (fixture) => {
        await fixture.open("deploy.sh");

        await fixture.fileGrid.openRemoteMenu("deploy.sh");
        await fixture.fileGrid.chooseMenuEntry("Open Externally and Watch");
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /open in the editor/);
    });

    suite.test(ConnectedToSshServer, "a double click opens a small text file in the editor, a binary one through the download", async (fixture) => {
        const opened = await fixture.application.page.holdBackendCalls("RpcFilesystem::open");
        await fixture.fileGrid.doubleClickRemote("notes.txt");
        const notes = documentEditor(fixture.application, fixture.pathOf("notes.txt"), fixture.captionOf("notes.txt"));
        await notes.waitUntilOpen();
        await notes.waitUntilShown();

        await fixture.fileGrid.doubleClickRemote("data.bin");
        await opened.waitForHeld(1);
        assert.match(JSON.stringify(await opened.heldArguments()), /data\.bin/);
        assert.equal(await documentEditor(fixture.application, fixture.pathOf("data.bin"), fixture.captionOf("data.bin")).isOpen(), false);
    });

    suite.test(ConnectedToSshServer, "a split right of File Tracking takes the documents", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("FileTracking", "SplitRight"));
        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["notes.txt"]);
        const fileTracking = await dockTabArea(fixture.application, "File Tracking");
        const documents = await dockTabArea(fixture.application, "notes.txt");
        assert.ok(fileTracking && documents);
        assert.equal(documents.top, fileTracking.top);
        assert.ok(documents.left > fileTracking.left, "the documents are right of File Tracking");
    });

    suite.test(ConnectedToSshServer, "File Tracking lists the document, Show in Editor brings its tab to the front", async (fixture) => {
        const document = await fixture.open("deploy.sh");
        await fixture.fileTracking.documentRow("deploy.sh").waitForCount(1);
        // The first tab of the document's area, the terminal by default, goes to the front.
        const [first] = await document.tabAreaLabels();
        await fixture.application.page.element(".lm-TabBar-tabLabel", first).click();
        assert.doesNotMatch((await document.tab().attribute("class")) ?? "", /lm-mod-current/);

        await fixture.fileTracking.documentAction("deploy.sh", "show-in-editor");
        await document.tab().waitForClass("lm-mod-current");
    });

    suite.test(ConnectedToSshServer, "Close in File Tracking asks about unsaved text, then closes the document and its tab", async (fixture) => {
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

    suite.test(ConnectedToSshServer, "Close in File Tracking closes a clean document at once, Cancel keeps an unsaved one, Save saves it first", async (fixture) => {
        const notes = await fixture.open("notes.txt");
        await fixture.fileTracking.documentRow("notes.txt").waitForCount(1);
        await fixture.fileTracking.documentAction("notes.txt", "close-document");
        await notes.element.waitForCount(0);
        await fixture.fileTracking.documentRow("notes.txt").waitForCount(0);
        assert.equal(await fixture.dialog.element.exists(), false);

        const document = await fixture.typedInto("deploy.sh", "# saved at its close");
        await fixture.fileTracking.documentAction("deploy.sh", "close-document");
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press("cancel");
        assert.equal(await document.isDirty(), true);
        await fixture.fileTracking.documentRow("deploy.sh").waitForCount(1);

        await fixture.fileTracking.documentAction("deploy.sh", "close-document");
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(saveAnswer);
        await document.element.waitForCount(0);
        await fixture.fileTracking.documentRow("deploy.sh").waitForCount(0);
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved at its close`);
    });

    suite.test(ConnectedToSshServer, "a save the server refuses tells why in its banner, Retry saves once the server allows it", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# retried");
        await fixture.server.changeMode(fixture.pathOf("deploy.sh"), "444");
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await document.pressSave();
        assert.match(await document.saveFailureText(), /permission denied/);
        assert.equal(await fixture.read("deploy.sh"), script);

        await fixture.server.changeMode(fixture.server.homeDirectory, "755");
        await document.retrySave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# retried`);
    });

    suite.test(ConnectedToSshServer, "a save to a path that became a directory on the server tells so in its banner", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# refused");
        await fixture.server.removeFile(fixture.pathOf("deploy.sh"));
        await fixture.server.run(["mkdir", fixture.pathOf("deploy.sh")]);

        await document.pressSave();
        assert.match(await document.saveFailureText(), /no longer a file/);
        assert.equal(await document.isDirty(), true);
    });

    suite.test(ConnectedToSshServer, "Keep server's of a file that is no longer plain text tells why and keeps the conflict", async (fixture) => {
        // Mixed line endings open as Raw text, which a Text document cannot take.
        const onServer = "a\r\nb\n";
        const document = await fixture.conflicting("deploy.sh", "# typed", onServer);

        await document.reload();
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /file on the server is no longer plain text/);
        await fixture.dialog.press("ok");
        assert.equal(await document.hasSaveConflict(), true);
        assert.equal(await document.isDirty(), true);
        assert.equal(await fixture.read("deploy.sh"), onServer);
    });

    suite.test(ConnectedWithLinkAndBigFile, "a link to a file open in the editor is refused in the user's language", async (fixture) => {
        await fixture.open("deploy.sh");

        const refused = await fixture.fileGrid.openRemoteInEditor(fixture.server.homeDirectory, "link.sh", fixture.captionOf("link.sh"));
        await fixture.dialog.waitUntilOpen();
        const text = await fixture.dialog.text();
        assert.match(text, /is open in the editor already, perhaps through a link to it/);
        assert.doesNotMatch(text, /backend\.fileTracking/);
        await fixture.dialog.press("ok");
        assert.equal(await refused.isOpen(), false);
    });

    suite.test(ConnectedWithLinkAndBigFile, "a link opens with its own path in the header, its save goes to the file it points to", async (fixture) => {
        const document = await fixture.edited("link.sh", "# through the link");
        assert.equal((await document.pathTooltip())?.split("\n")[0], fixture.captionOf("link.sh"));
        assert.equal(await fixture.read("deploy.sh"), `${script}# through the link`);
        assert.equal((await fixture.server.run(["readlink", fixture.pathOf("link.sh")])).toString("utf8").trim(), "deploy.sh");
    });

    suite.test(ConnectedWithLinkAndBigFile, "a file on the server over the size limit offers to open it externally instead", async (fixture) => {
        const document = await fixture.fileGrid.openRemoteInEditor(fixture.server.homeDirectory, "big.txt", fixture.captionOf("big.txt"));
        await fixture.dialog.waitUntilOpen();
        assert.match(await fixture.dialog.text(), /Too Large for the Editor/);

        await fixture.dialog.press("no");
        assert.equal(await document.isOpen(), false);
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

        suite.test(connectedToFtpServer(kind), `a file changed on ${kind} shows the conflict on save, Replace on server uploads the editor's text`, async (fixture) => {
            const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
            assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");

            await document.overwrite();
            await document.waitForDirty(false);
            assert.equal(await fixture.read("deploy.sh"), `${script}# typed`);
        });

        suite.test(connectedToFtpServer(kind), `a write-protected file on ${kind} opens read-only`, async (fixture) => {
            const document = await fixture.open("locked.txt");
            assert.equal(await document.isReadOnly(), true);
            assert.equal(await document.saveButton().exists(), false);
        });
    }

    suite.test(connectedToFtpServer("pyftpdlib"), "a server without MLST and SIZE is announced, its documents are marked unchecked and save", async (fixture) => {
        await fixture.dialog.waitUntilOpen();
        const notice = await fixture.dialog.text();
        assert.ok(notice.includes(fixture.server.host), `the notice names ${fixture.server.host}: ${notice}`);
        assert.match(notice, /neither MLST nor SIZE/);
        await fixture.dialog.press("ok");

        const document = await fixture.edited("deploy.sh", "# saved");
        const mark = document.element.byTestId("document-unchecked");
        assert.match((await mark.attribute("title")) ?? "", /without checking for changes made elsewhere/);
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved`);
    });
});

new Suite("Documents of a session").define((suite) => {
    suite.test(ConnectedToSshServer, "closing a session asks about each unsaved document in turn, Save then Discard closes it with the first saved", async (fixture) => {
        const deploy = await fixture.typedInto("deploy.sh", "# saved on close");
        const notes = await fixture.typedInto("notes.txt", "# discarded");
        const ids = [await deploy.documentId(), await notes.documentId()];

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        assert.match((await deploy.tab().attribute("class")) ?? "", /lm-mod-current/);
        await fixture.dialog.press(saveAnswer);
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        assert.match((await notes.tab().attribute("class")) ?? "", /lm-mod-current/);
        await fixture.dialog.press(discardAnswer);

        await fixture.session.waitUntilGone();
        assert.equal(await fixture.read("deploy.sh"), `${script}# saved on close`);
        assert.equal(await fixture.read("notes.txt"), script);
        await fixture.application.sessions.waitForDocumentCount(0);
        for (const id of ids)
            await fixture.application.waitForOutput(`DocumentStore: closed ${id}`);
    });

    suite.test(ConnectedToSshServer, "Cancel at the second document keeps the session and both documents, the next close asks again", async (fixture) => {
        const deploy = await fixture.typedInto("deploy.sh", "# first");
        const notes = await fixture.typedInto("notes.txt", "# second");

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(discardAnswer);
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        await fixture.dialog.press("cancel");

        assert.equal(await fixture.session.exists(), true);
        assert.equal(await deploy.isDirty(), true);
        assert.equal(await notes.isDirty(), true);
        await fixture.application.sessions.waitForDocumentCount(2);
        // The Discard of the stopped close is not kept.
        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press("cancel");
        assert.equal(await fixture.read("deploy.sh"), script);
    });

    suite.test(ConnectedToSshServer, "a save that fails stops the close with its banner, nothing else is asked and the session stays", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# refused");
        const notes = await fixture.typedInto("notes.txt", "# not asked");
        await fixture.server.changeMode(fixture.pathOf("deploy.sh"), "444");
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);

        // The failure is answered where the next question would be asked.
        await document.waitForSaveFailure();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(await document.isDirty(), true);
        assert.equal(await notes.isDirty(), true);
        // A session on its way out would not ask again.
        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press("cancel");
        assert.equal(await fixture.session.exists(), true);
    });

    suite.test(ConnectedToSshServer, "the tab's × asks too, a close once the answers are in asks nothing more", async (fixture) => {
        await fixture.typedInto("notes.txt", "# discarded");

        await fixture.session.requestCloseWithTab();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        await fixture.dialog.pressTogetherWith(discardAnswer, fixture.session.endButton);

        await fixture.session.waitUntilGone();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(await fixture.read("notes.txt"), script);
        await fixture.application.sessions.waitForDocumentCount(0);
    });

    suite.test(ConnectedToLimitedSshServer, "the window's close asks on while Save goes, then shows the save's progress and ends once it is done", async (fixture) => {
        await fixture.typedInto("large.txt", "# saved on close");
        await fixture.typedInto("notes.txt", "# discarded");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("large.txt")));
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")), "asked before the save is done");
        await fixture.dialog.press(discardAnswer);

        await fixture.saveProgress.waitUntilOpen();
        assert.deepEqual((await fixture.saveProgress.documents()).map((saving) => saving.name), ["large.txt"]);
        await fixture.saveProgress.waitForSentPast("large.txt", 0);
        assert.equal(await fixture.application.waitForExit(), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved on close`);
        assert.equal(await fixture.read("notes.txt"), script);
    });

    suite.test(ConnectedToLimitedSshServer, "a save under way from before the close is waited for without a question", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# saved before the close");
        await large.pressSave();

        await fixture.application.requestClose();
        await fixture.saveProgress.waitUntilOpen();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(await fixture.application.waitForExit(), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved before the close`);
    });

    suite.test(ConnectedToSlowSshServer, "Back to the App keeps the app and the save, a document edited meanwhile is asked about once it is saved", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# first");
        await fixture.savedOnClose("large.txt");

        await fixture.saveProgress.backToTheApp();
        assert.equal(fixture.application.running, true);
        await large.typeAtEnd("# typed during the save");
        await fixture.application.requestClose();

        // Still being saved: not asked about, its save is waited for first.
        await fixture.saveProgress.waitUntilOpen();
        assert.deepEqual((await fixture.saveProgress.documents()).map((saving) => saving.name), ["large.txt"]);
        assert.equal(await fixture.dialog.element.exists(), false);
        await fixture.dialog.waitUntilOpen(slowSave);
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("large.txt")));
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`, "asked once the save was done");
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(discardAnswer)), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`);
    });

    suite.test(ConnectedToSlowSshServer, "Escape on the save progress is Back to the App", async (fixture) => {
        await fixture.typedInto("large.txt", "# saved");
        await fixture.savedOnClose("large.txt");

        await fixture.application.page.press("Escape");

        await fixture.saveProgress.waitUntilClosed();
        assert.equal(fixture.application.running, true);
        assert.equal(await fixture.dialog.element.exists(), false);
    });

    suite.test(ConnectedToSlowSshServer, "Quit Without Waiting names the documents first, Cancel waits on, Quit ends the app before the save", async (fixture) => {
        await fixture.typedInto("large.txt", "# not saved");
        await fixture.savedOnClose("large.txt");

        await fixture.saveProgress.quitWithoutWaiting();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(fixture.captionOf("large.txt")));
        await fixture.dialog.press("cancel");
        await fixture.saveProgress.waitUntilOpen();
        assert.equal(fixture.application.running, true);

        await fixture.saveProgress.quitWithoutWaiting();
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting("yes")), 0);
        assert.equal(await fixture.read("large.txt"), largeText);
    });

    suite.test(ConnectedToSlowSshServer, "Keep a Local Copy and Quit in the save progress keeps the text being saved and ends the app", async (fixture) => {
        await fixture.typedInto("large.txt", "# kept locally");
        await fixture.savedOnClose("large.txt");
        assert.equal(await fixture.saveProgress.offersLocalCopy(), true);

        assert.equal(await fixture.application.exitThrough(() => fixture.saveProgress.keepLocalCopyAndQuit()), 0);
        const [backup, ...others] = fixture.backups();
        assert.deepEqual(others, []);
        assert.ok(backup !== undefined, "the close kept a local copy");
        assert.equal(backup.content, `${largeText}# kept locally`);
        assert.equal(backup.facts.path, fixture.pathOf("large.txt"));
    });

    suite.test(ConnectedToLimitedSshServer, "the last save ending while Quit Without Waiting asks takes the question away and ends the app", async (fixture) => {
        await fixture.typedInto("large.txt", "# saved after all");
        await fixture.savedOnClose("large.txt");
        await fixture.saveProgress.quitWithoutWaiting();
        await fixture.dialog.waitUntilOpen();

        assert.equal(await fixture.application.waitForExit(), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved after all`);
    });

    suite.test(ConnectedToSlowSshServer, "two saves: the one done is marked, the dialog waits for the other", async (fixture) => {
        await fixture.typedInto("large.txt", "# large");
        await fixture.typedInto("deploy.sh", "# small");
        await fixture.application.requestClose();
        await fixture.dialog.press(saveAnswer);
        await fixture.dialog.press(saveAnswer);
        await fixture.saveProgress.waitUntilOpen();

        await fixture.application.page.waitFor(
            `document.querySelector('[data-test-id="saving-document"][data-test-name="deploy.sh"]')?.hasAttribute("data-test-done") === true`,
            "the small save to be marked done",
        );
        const documents = await fixture.saveProgress.documents();
        assert.deepEqual(documents.map((saving) => [saving.name, saving.done]), [["large.txt", false], ["deploy.sh", true]]);
        assert.equal(await fixture.read("deploy.sh"), `${script}# small`);
        await fixture.saveProgress.backToTheApp();
    });

    suite.test(ConnectedToSlowSshServer, "a close request while the save progress shows draws the eye to it and asks nothing", async (fixture) => {
        await fixture.typedInto("large.txt", "# saved");
        await fixture.savedOnClose("large.txt");
        const before = await fixture.saveProgress.attention();

        await fixture.application.requestClose();
        await fixture.application.waitForOutput("The window asks to close (request 2)");

        await fixture.application.page.waitFor(
            `document.querySelector('[data-test-id="save-progress"]')?.getAttribute("data-test-attention") !== ${JSON.stringify(before)}`,
            "the dialog to draw the eye",
        );
        assert.equal(await fixture.dialog.element.exists(), false);
        await fixture.saveProgress.backToTheApp();
    });

    suite.test(ConnectedToSshServer, "a close request while the window's close asks draws the eye to the question", async (fixture) => {
        await fixture.typedInto("deploy.sh", "# asked");
        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        const question = await fixture.dialog.question();
        const before = await fixture.dialog.attention();

        await fixture.application.requestClose();
        await fixture.application.waitForOutput("The window asks to close (request 2)");

        await fixture.application.page.waitFor(
            `document.querySelector('dialog[open] [data-test-question]')?.getAttribute("data-test-attention") !== ${JSON.stringify(before)}`,
            "the question to draw the eye",
        );
        assert.equal(await fixture.dialog.question(), question);
        await fixture.dialog.press("cancel");
    });

    suite.test(ConnectedToSlowSshServer, "a save that fails while the progress shows closes it and stops the close with its banner", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# refused");
        await fixture.savedOnClose("large.txt");
        await fixture.saveProgress.waitForSentPast("large.txt", 0);

        // The temporary file is open already, its rename into place is refused.
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await large.waitForSaveFailure(slowSave);
        await fixture.saveProgress.waitUntilClosed();
        assert.equal(await fixture.dialog.element.exists(), false, "the close stops, nothing is asked again");
        await large.waitUntilShown();
        assert.equal(fixture.application.running, true);
        assert.equal(await large.isDirty(), true);
    });

    suite.test(ConnectedToSlowSshServer, "an earlier save failing while the window's close asks takes the question away and stops the close", async (fixture) => {
        const notes = await fixture.typedInto("notes.txt", "# asked");
        const large = await fixture.typedInto("large.txt", "# refused");
        await large.pressSave();

        // Refused at the temporary file or at its rename, the failure comes while the question is on screen.
        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await large.waitForSaveFailure(slowSave);
        await fixture.dialog.waitUntilClosed();
        await large.waitUntilShown();
        assert.equal(fixture.application.running, true);
        assert.equal(await notes.isDirty(), true);
    });

    suite.test(ConnectedToLimitedSshServer, "a session close waiting for its save is taken over by the window's close, which asks about the rest", async (fixture) => {
        await fixture.typedInto("large.txt", "# saved by the session close");
        await fixture.typedInto("notes.txt", "# discarded at the window's close");
        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("large.txt")));
        await fixture.dialog.press(saveAnswer);

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        await fixture.dialog.press(discardAnswer);
        await fixture.saveProgress.waitUntilOpen();
        assert.equal(await fixture.application.waitForExit(), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved by the session close`);
        assert.equal(await fixture.read("notes.txt"), script);
    });

    suite.test(ConnectedToSlowSshServer, "a session close the window's close took over goes on once that is cancelled and its save is done", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# saved by the session close");
        const notes = await fixture.typedInto("notes.txt", "# discarded at the session close");
        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(saveAnswer);

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        await fixture.dialog.press("cancel");
        assert.equal(await fixture.dialog.element.exists(), false);

        // The session close asks about the rest once its save is done, as it was asked to.
        await fixture.dialog.waitUntilOpen(slowSave);
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("notes.txt")));
        assert.equal(await large.isDirty(), false);
        assert.equal(await notes.isDirty(), true);
        await fixture.dialog.press(discardAnswer);
        await fixture.session.waitUntilGone();
        assert.equal(fixture.application.running, true);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved by the session close`);
        assert.equal(await fixture.read("notes.txt"), script);
    });

    suite.test(ConnectedToSlowSshServer, "a session close waits for a save under way instead of asking, then asks about an edit made meanwhile", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# first");
        await large.pressSave();
        await fixture.open("notes.txt");
        await fixture.session.requestEnd();
        // It shows the document it waits for.
        await large.waitUntilShown();
        assert.equal(await fixture.dialog.element.exists(), false);
        await large.typeAtEnd("# typed during the save");

        await fixture.dialog.waitUntilOpen(slowSave);
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("large.txt")));
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`, "asked once the save was done");
        await fixture.dialog.press(discardAnswer);
        await fixture.session.waitUntilGone();
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`);
    });

    suite.test(ConnectedToLimitedSshServer, "the tab's x of a document being saved closes it once the save is done, asking nothing", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# saved");
        await large.pressSave();
        await fixture.open("notes.txt");

        await large.requestClose();
        // It shows the document it waits for.
        await large.waitUntilShown();
        assert.equal(await fixture.dialog.element.exists(), false);
        await large.element.waitForCount(0, slowSave);
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(await fixture.read("large.txt"), `${largeText}# saved`);
    });

    suite.test(ConnectedToSlowSshServer, "a tab close waiting for a save asks nothing over the window's close, which asks once and ends", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# first");
        await large.pressSave();
        await fixture.open("notes.txt");
        await large.requestClose();
        await large.waitUntilShown();
        await large.typeAtEnd("# typed during the save");

        await fixture.application.requestClose();
        await fixture.saveProgress.waitUntilOpen();
        await fixture.dialog.waitUntilOpen(slowSave);
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("large.txt")));
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`, "asked once the save was done");

        // The question is the window's: Discard ends the app, it does not only close the tab.
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(discardAnswer)), 0);
        assert.equal(await fixture.read("large.txt"), `${largeText}# first`);
    });

    suite.test(ConnectedToSshServer, "a save that fails stops the window's close with its banner, the app keeps running", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# refused");
        const notes = await fixture.typedInto("notes.txt", "# not asked");
        await fixture.server.changeMode(fixture.pathOf("deploy.sh"), "444");
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);

        await document.waitForSaveFailure();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(fixture.application.running, true);
        assert.equal(await document.isDirty(), true);
        assert.equal(await notes.isDirty(), true);
        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press("cancel");
    });

    suite.test(ConnectedThroughRelay, "a document keeps its unsaved text and its place over a reconnect, saves fail without the server and go after", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# through the reconnect");
        const labels = await document.tabAreaLabels();

        await fixture.loseServer();
        await document.waitForConnectionBanner("not-connected");
        await document.saveButton().click();
        assert.match(await document.saveFailureText(), /not connected/);
        await fixture.beginReconnect();
        await document.waitForConnectionBanner("reconnecting");
        await fixture.finishReconnect();

        await document.waitForConnectionBanner(null);
        assert.deepEqual(await document.tabAreaLabels(), labels);
        assert.equal(await document.isDirty(), true);
        await document.retrySave();
        await document.waitForDirty(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# through the reconnect`);
    });

    suite.test(ConnectedThroughRelay, "after a reconnect the next document of a split placement joins the restored split", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("Terminal", "SplitBelow"));
        const deploy = await fixture.open("deploy.sh");
        assert.deepEqual(await deploy.tabAreaLabels(), ["deploy.sh"]);

        await fixture.loseServer();
        await fixture.beginReconnect();
        await fixture.finishReconnect();
        await fixture.fileGrid.waitForRemoteListing();

        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["deploy.sh", "notes.txt"]);
    });

    suite.test(ConnectedThroughRelay, "after a reconnect a document opens next to the last restored one", async (fixture) => {
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("Terminal", "SplitBelow"));
        const deploy = await fixture.open("deploy.sh");
        await fixture.changeSettings(() => fixture.application.settings.placeDocuments("FileExplorer", "Tab"));
        await fixture.changeSettings(() => fixture.application.settings.toggle("setting-general-general-editor-nextToLastDocument"));

        await fixture.loseServer();
        await fixture.beginReconnect();
        await fixture.finishReconnect();
        await fixture.fileGrid.waitForRemoteListing();

        const notes = await fixture.open("notes.txt");
        assert.deepEqual(await notes.tabAreaLabels(), ["deploy.sh", "notes.txt"]);
        assert.deepEqual(await deploy.tabAreaLabels(), ["deploy.sh", "notes.txt"]);
    });

    suite.test(ConnectedThroughRelay, "a document closed while the session reconnects stays closed after the reconnect", async (fixture) => {
        const closed = await fixture.open("notes.txt");
        const kept = await fixture.typedInto("deploy.sh", "# kept");
        await fixture.loseServer();
        await fixture.beginReconnect();

        // The layout the reconnect restores was taken before, with the closed document's tab.
        await closed.close();
        await fixture.finishReconnect();

        await kept.waitUntilOpen();
        assert.equal(await closed.isOpen(), false);
        assert.equal(await kept.isDirty(), true);
        await fixture.application.sessions.waitForDocumentCount(1);
    });

    suite.test(ConnectedThroughRelay, "a session that gave up reconnecting keeps its documents until it is closed", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# not saved");
        await fixture.loseServer();
        await fixture.beginReconnect();
        await document.waitForConnectionBanner("reconnecting");

        await fixture.session.cancelReconnect();

        await document.waitForConnectionBanner("not-connected");
        assert.equal(await document.isDirty(), true);
        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(discardAnswer);
        await fixture.session.waitUntilGone();
        await fixture.application.sessions.waitForDocumentCount(0);
    });
    suite.test(ConnectedThroughRelay, "without the server the window's close offers a local copy: Back to the App shows the banner, Keep ends the app", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# not saved");
        await fixture.loseServer();
        await document.waitForConnectionBanner("not-connected");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
        assert.ok((await fixture.dialog.text()).includes(fixture.captionOf("deploy.sh")));
        await fixture.dialog.press("cancel");
        assert.match(await document.saveFailureText(), /not connected/);
        assert.equal(fixture.application.running, true);
        assert.deepEqual(fixture.backups(), []);

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting("yes")), 0);
        assert.equal(await fixture.read("deploy.sh"), script);
        const [backup, ...others] = fixture.backups();
        assert.deepEqual(others, []);
        assert.ok(backup !== undefined, "the close kept a local copy");
        assert.equal(backup.content, `${script}# not saved`);
        assert.equal(backup.contentName, "content");
        assert.equal(backup.facts.path, fixture.pathOf("deploy.sh"));
        assert.equal(backup.facts.mode, "Text");
    });

    suite.test(ConnectedThroughRelay, "a local copy kept at close opens again unsaved when the session connects after a restart, its save removes it", async (fixture) => {
        await fixture.keptLocallyAtClose("deploy.sh", "# kept over a restart");
        assert.equal(fixture.backups().length, 1);

        const restored = await fixture.restartedWith("deploy.sh");
        await restored.waitUntilOpen();
        await restored.waitForRestoredBanner(true);
        assert.match(await restored.restoredBannerText(), /local copy/);
        assert.equal(await restored.isDirty(), true);
        await restored.saveButton().click();
        await restored.waitForDirty(false);
        await restored.waitForRestoredBanner(false);
        assert.equal(await fixture.read("deploy.sh"), `${script}# kept over a restart`);
        assert.deepEqual(fixture.backups(), []);
    });

    suite.test(ConnectedThroughRelay, "a local copy of a file changed on the server meanwhile saves into a conflict, not over the change", async (fixture) => {
        await fixture.keptLocallyAtClose("deploy.sh", "# kept");
        await fixture.server.writeFile(fixture.pathOf("deploy.sh"), "changed meanwhile\n");

        const restored = await fixture.restartedWith("deploy.sh");
        await restored.waitForRestoredBanner(true);
        await restored.saveButton().click();
        await restored.waitForSaveConflict();
        assert.equal(await fixture.read("deploy.sh"), "changed meanwhile\n");
        assert.equal(fixture.backups().length, 1);
    });

    suite.test(ConnectedThroughRelay, "Keep server's on a local copy that met a conflict takes the server's file and removes the copy", async (fixture) => {
        await fixture.keptLocallyAtClose("deploy.sh", "# kept");
        await fixture.server.writeFile(fixture.pathOf("deploy.sh"), "changed meanwhile\n");
        const restored = await fixture.restartedWith("deploy.sh");
        await restored.waitForRestoredBanner(true);
        await restored.saveButton().click();
        await restored.waitForSaveConflict();
        await fixture.fileTracking.backupRow("deploy.sh").waitForCount(1);

        await restored.reload();
        await restored.waitForDirty(false);
        await restored.waitForRestoredBanner(false);
        assert.equal(await restored.hasSaveConflict(), false);
        await fixture.fileTracking.backupRow("deploy.sh").waitForCount(0);
        assert.deepEqual(fixture.backups(), []);
        assert.equal(await fixture.read("deploy.sh"), "changed meanwhile\n");
    });

    suite.test(ConnectedThroughRelay, "File Tracking lists a local copy: Open brings it back after its document was closed, Delete removes it", async (fixture) => {
        await fixture.keptLocallyAtClose("deploy.sh", "# listed");
        const restored = await fixture.restartedWith("deploy.sh");
        await restored.waitForRestoredBanner(true);
        await fixture.fileTracking.backupRow("deploy.sh").waitForCount(1);

        await restored.requestClose();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(discardAnswer);
        await restored.element.waitForCount(0);
        assert.equal(fixture.backups().length, 1, "closing without saving keeps the copy");

        await fixture.fileTracking.backupAction("deploy.sh", "open-backup");
        await restored.waitForRestoredBanner(true);
        assert.equal(await restored.isDirty(), true);
        await restored.requestClose();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(discardAnswer);

        await fixture.fileTracking.backupAction("deploy.sh", "delete-backup");
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes("deploy.sh"));
        await fixture.dialog.press("yes");
        await fixture.fileTracking.backupRow("deploy.sh").waitForCount(0);
        assert.deepEqual(fixture.backups(), []);
        assert.equal(await fixture.read("deploy.sh"), script);
    });

    suite.test(ConnectedThroughRelay, "without the server ending the session offers a local copy: Back to the App keeps the session, Keep ends it", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# kept at the session's end");
        await fixture.loseServer();
        await document.waitForConnectionBanner("not-connected");

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
        assert.ok((await fixture.dialog.text()).includes(fixture.captionOf("deploy.sh")));
        await fixture.dialog.press("cancel");
        assert.match(await document.saveFailureText(), /not connected/);
        assert.equal(await document.isOpen(), true);
        assert.deepEqual(fixture.backups(), []);

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
        await fixture.dialog.press("yes");
        await fixture.session.waitUntilGone();
        await fixture.application.sessions.waitForDocumentCount(0);
        const [backup, ...others] = fixture.backups();
        assert.deepEqual(others, []);
        assert.ok(backup !== undefined, "ending the session kept a local copy");
        assert.equal(backup.content, `${script}# kept at the session's end`);

        fixture.relay.release();
        await fixture.application.connect();
        const restored = documentEditor(fixture.application, fixture.pathOf("deploy.sh"), fixture.captionOf("deploy.sh"));
        await restored.waitForRestoredBanner(true);
        assert.equal(await restored.isDirty(), true);
    });

    suite.test(ConnectedThroughRelay, "without the server Discard in the window's close keeps no copy and ends the app", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# not saved");
        await fixture.loseServer();
        await document.waitForConnectionBanner("not-connected");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting(discardAnswer)), 0);
        assert.equal(await fixture.read("deploy.sh"), script);
        assert.deepEqual(fixture.backups(), []);
    });

    suite.test(ConnectedThroughRelay, "the window's close shows a reload under way, a second request draws the eye to it, it ends after the reload", async (fixture) => {
        const document = await fixture.conflicting("deploy.sh", "# typed", "changed on the server\n");
        fixture.relay.hold();
        await document.reload();

        await fixture.application.requestClose();
        await fixture.saveProgress.waitUntilOpen();
        assert.deepEqual((await fixture.saveProgress.documents()).map((busy) => [busy.name, busy.done]), [["deploy.sh", false]]);
        assert.ok((await fixture.saveProgress.element.texts()).join("").includes("Reloading"));
        assert.equal(await fixture.dialog.element.exists(), false, "a document being reloaded is not asked about");
        const before = await fixture.saveProgress.attention();
        await fixture.application.requestClose();
        await fixture.application.waitForOutput("The window asks to close (request 2)");
        await fixture.application.page.waitFor(
            `document.querySelector('[data-test-id="save-progress"]')?.getAttribute("data-test-attention") !== ${JSON.stringify(before)}`,
            "the dialog to draw the eye",
        );

        // Reloaded, the document has no changes left: the app ends.
        assert.equal(await fixture.application.exitThrough(async () => fixture.relay.release()), 0);
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");
    });

    suite.test(ConnectedToSshServer, "a save that meets a conflict stops the session's close with its banner, the session stays", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# typed");
        await fixture.server.writeFile(fixture.pathOf("deploy.sh"), "changed on the server\n");

        await fixture.session.requestEnd();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(saveAnswer);
        await document.waitForSaveConflict();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(await fixture.session.exists(), true);
        assert.equal(await document.isDirty(), true);
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");
    });

    suite.test(ConnectedToSshServer, "a save that meets a conflict stops the window's close with its banner, the app keeps running", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# typed");
        await fixture.server.writeFile(fixture.pathOf("deploy.sh"), "changed on the server\n");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        await fixture.dialog.press(saveAnswer);
        await document.waitForSaveConflict();
        assert.equal(await fixture.dialog.element.exists(), false);
        assert.equal(fixture.application.running, true);
        assert.equal(await document.isDirty(), true);
        assert.equal(await fixture.read("deploy.sh"), "changed on the server\n");
    });

    suite.test(ConnectedToSlowSshServer, "a save that fails while Quit Without Waiting asks takes the question away and stops the close", async (fixture) => {
        const large = await fixture.typedInto("large.txt", "# refused");
        await fixture.savedOnClose("large.txt");
        await fixture.saveProgress.waitForSentPast("large.txt", 0);
        await fixture.saveProgress.quitWithoutWaiting();
        await fixture.dialog.waitUntilOpen();

        // The temporary file is open already, its rename into place is refused.
        await fixture.server.changeMode(fixture.server.homeDirectory, "555");

        await large.waitForSaveFailure(slowSave);
        await fixture.dialog.waitUntilClosed();
        await fixture.saveProgress.waitUntilClosed();
        await large.waitUntilShown();
        assert.equal(fixture.application.running, true);
        assert.equal(await large.isDirty(), true);
    });

    suite.test(ConnectedThroughTwoRelays, "a save losing its server while local copies are kept is asked about next, then kept too", async (fixture) => {
        const notes = await fixture.typedIntoSecond("notes.txt", "# kept next");
        fixture.secondRelay.hold();
        await notes.pressSave();
        await notes.waitForTabSaving(true);
        await fixture.session.select();
        const deploy = await fixture.typedInto("deploy.sh", "# kept first");
        await fixture.loseServer();
        await deploy.waitForConnectionBanner("not-connected");

        await fixture.application.requestClose();
        await fixture.dialog.waitUntilOpen();
        assert.ok((await fixture.dialog.text()).includes(unsavedQuestion("deploy.sh")));
        await fixture.dialog.press(saveAnswer);
        assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
        assert.equal((await fixture.dialog.text()).includes(fixture.pathOf("notes.txt")), false, "a save under way is not asked about");

        // notes.txt loses its server while the copy of deploy.sh is being kept.
        const keeping = await fixture.application.page.holdBackendCalls("DocumentBackups::keep");
        await fixture.dialog.press("yes");
        await keeping.waitForHeld(1);
        fixture.secondRelay.drop();
        await notes.waitForSaveFailure();
        await keeping.release();

        await fixture.dialog.waitUntilOpen();
        const question = await fixture.dialog.text();
        assert.ok(question.includes(keepLocalCopyQuestion));
        assert.ok(question.includes(fixture.pathOf("notes.txt")), `asked about notes.txt: ${question}`);
        assert.equal(question.includes(fixture.pathOf("deploy.sh")), false, "deploy.sh is kept already");
        assert.equal(await fixture.application.exitThrough(() => fixture.dialog.pressWithoutWaiting("yes")), 0);
        assert.deepEqual(
            fixture.backups().map((backup) => backup.content).sort(),
            [`${script}# kept first`, `${script}# kept next`],
        );
    });

    suite.test(ConnectedThroughRelay, "a local copy that cannot be written stops the window's close and says why", async (fixture) => {
        const document = await fixture.typedInto("deploy.sh", "# not kept");
        await fixture.loseServer();
        await document.waitForConnectionBanner("not-connected");
        // A file where the copies go: no directory can be made there.
        const backups = path.join(fixture.home.applicationStateDirectory, "document-backups");
        fs.mkdirSync(path.dirname(backups), {recursive: true});
        fs.writeFileSync(backups, "");

        try {
            await fixture.application.requestClose();
            await fixture.dialog.waitUntilOpen();
            await fixture.dialog.press(saveAnswer);
            assert.ok((await fixture.dialog.text()).includes(keepLocalCopyQuestion));
            await fixture.dialog.press("yes");

            await fixture.dialog.waitUntilOpen();
            const failure = await fixture.dialog.text();
            assert.ok(failure.includes("No Local Copy"), failure);
            assert.ok(failure.includes(fixture.captionOf("deploy.sh")), failure);
            await fixture.dialog.press("ok");
            assert.equal(fixture.application.running, true);
            assert.equal(await document.isDirty(), true);
            await document.waitUntilShown();
        } finally {
            fs.rmSync(backups);
        }
        assert.deepEqual(fixture.backups(), []);
    });
});
