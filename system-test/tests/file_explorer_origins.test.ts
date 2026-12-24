import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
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
import type {Application, FileGrid, FtpServer, Home, Session, SshServer} from "../framework/index.ts";

const localFile = "local.txt";
const localDirectory = "local folder";
/** Only in the local directory, tells its listing from the one of the home. */
const nestedFile = "nested.txt";
const remoteFile = "remote.txt";
const desktopFileName = "desktop.txt";
const remoteOnlyOnce = "Only one side can show the server.";
const uploadEntries = ["Upload", "Upload as Archive", "Upload and Watch"];
const showHiddenFilesSetting = "setting-general-general-userInterface-showHiddenFilesLocally";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondLocal = 2;

/** An application with a session on an SSH server. Each side lists a file with a name of its own. */
class ConnectedToServer extends Fixture {
    application!: Application;
    fileGrid!: FileGrid;
    home!: Home;
    server!: SshServer | FtpServer;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        await this.open(server, (home) => sshSession(home, server), (home) => trustHostKeys(home, server));
        this.fileGrid = await this.connect();
    }

    protected async open(
        server: SshServer | FtpServer,
        sessionOf: (home: Home) => ReturnType<typeof sshSession> | ReturnType<typeof ftpSession>,
        trust: (home: Home) => Promise<void>,
    ): Promise<void> {
        this.server = server;
        await server.writeFile(`${server.homeDirectory}/${remoteFile}`, "remote\n");
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions["test server"] = {...sessionOf(home), queueOptions: {startInPausedState: false}};
        });
        fs.writeFileSync(this.inHome(localFile), "local\n");
        fs.mkdirSync(this.inHome(localDirectory));
        fs.writeFileSync(this.inHome(localDirectory, nestedFile), "nested\n");
        await trust(this.home);
        this.application = await this.startApplication({home: this.home});
    }

    protected openSession(): Promise<Session> {
        return this.application.connect();
    }

    /** Opens the session in one more tab, resolves with its file explorer once both sides list their files. */
    async connect(): Promise<FileGrid> {
        const fileGrid = await (await this.openSession()).fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        await fileGrid.item(local, localFile).waitForCount(1);
        return fileGrid;
    }

    /** Shows the server on the left and a second local side on the right, which lists the local directory. */
    async showServerNextToSecondLocalSide(): Promise<void> {
        await this.fileGrid.showOrigin(1, "local");
        await this.fileGrid.item(secondLocal, localDirectory).doubleClick();
        await this.fileGrid.item(secondLocal, nestedFile).waitForCount(1);
        await this.fileGrid.showOrigin(0, "remote");
        assert.deepEqual(await this.fileGrid.shownSides(), [false, true, true]);
    }

    /** Checks that the second local side got the file of the server, and the home did not. */
    async waitForDownloadToSecondLocalSide(): Promise<void> {
        await this.fileGrid.item(secondLocal, remoteFile).waitForCount(1);
        assert.equal(fs.readFileSync(this.inHome(localDirectory, remoteFile), "utf8"), "remote\n");
        assert.ok(!fs.existsSync(this.inHome(remoteFile)));
    }

    inHome(...names: string[]): string {
        return path.join(this.home.directory, ...names);
    }
}

class ConnectedToFtpServer extends ConnectedToServer {
    override async setup(): Promise<void> {
        const server = await this.startFtpServer({kind: "vsftpd"});
        await this.open(server, () => ftpSession(server), async () => {});
        this.fileGrid = await this.connect();
    }

    protected override async openSession(): Promise<Session> {
        const session = await this.application.sessions.beginConnect();
        await answerPasswordPrompt(this.application, this.server.password);
        await session.waitUntilOpen();
        return session;
    }
}

new Suite("Local or Remote in each column of the file explorer").define((suite) => {
    for (const [fixtureClass, server] of [[ConnectedToServer, "an SSH server"], [ConnectedToFtpServer, "an FTP server"]] as const) {
        suite.test(fixtureClass, `both columns can show local files in a session on ${server}`, async ({fileGrid}) => {
            await fileGrid.showOrigin(1, "local");

            assert.deepEqual(await fileGrid.originsByColumn(), ["local", "local"]);
            await fileGrid.item(secondLocal, localFile).waitForCount(1);

            await fileGrid.showOrigin(0, "remote");
            assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);
            assert.equal(await fileGrid.item(remote, remoteFile).count(), 1);
        });
    }

    suite.test(ConnectedToServer, "a single column shows the side its button belongs to", async ({fileGrid}) => {
        await fileGrid.otherColumnButton(local).click();
        assert.deepEqual(await fileGrid.originsByColumn(), ["local"]);
        await fileGrid.otherColumnButton(local).click();
        assert.deepEqual(await fileGrid.originsByColumn(), ["local", "remote"]);

        await fileGrid.otherColumnButton(remote).click();
        assert.deepEqual(await fileGrid.originsByColumn(), ["remote"]);
        await fileGrid.showOrigin(0, "local");
        assert.deepEqual(await fileGrid.originsByColumn(), ["local"]);
    });

    suite.test(ConnectedToServer, "a column says why it cannot show the server while the other one does", async ({fileGrid}) => {
        assert.equal(await fileGrid.originRefusal(0, "remote"), remoteOnlyOnce);
        assert.equal(await fileGrid.originRefusal(1, "local"), "");

        await fileGrid.showOrigin(1, "local");

        assert.equal(await fileGrid.originRefusal(0, "remote"), "");
        assert.equal(await fileGrid.originRefusal(1, "remote"), "");
    });

    suite.test(ConnectedToServer, "only a local and a remote side next to each other can be swapped", async ({fileGrid}) => {
        assert.ok(await fileGrid.offersSwap(0));

        await fileGrid.showOrigin(1, "local");
        assert.ok(!(await fileGrid.offersSwap(0)));

        await fileGrid.otherColumnButton(local).click();
        assert.ok(!(await fileGrid.offersSwap(0)));
    });

    suite.test(ConnectedToServer, "a picked origin stays in its session", async (fixture) => {
        const {application, fileGrid} = fixture;
        const other = await fixture.connect();
        await fileGrid.session.select();

        // Looks like swapped columns, but the user picked both origins.
        await fileGrid.showOrigin(1, "local");
        await fileGrid.showOrigin(0, "remote");

        assert.deepEqual(await other.originsByColumn(), ["local", "remote"]);
        assert.deepEqual(await (await fixture.connect()).originsByColumn(), ["local", "remote"]);

        await application.settings.open();
        const loads = await application.sessionConfigurations.loads();
        await application.settings.toggle(showHiddenFilesSetting);
        await application.sessionConfigurations.waitForLoads(loads + 1);
        await application.settings.close();
        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);
    });

    suite.test(ConnectedToServer, "a swap in another session leaves two local sides and a single one alone", async (fixture) => {
        const {fileGrid} = fixture;
        const single = await fixture.connect();
        await single.otherColumnButton(remote).click();
        const swapped = await fixture.connect();
        await fileGrid.session.select();
        await fileGrid.showOrigin(1, "local");
        await swapped.session.select();

        await swapped.swapSides(0);

        assert.deepEqual(await swapped.originsByColumn(), ["remote", "local"]);
        assert.deepEqual(await fileGrid.sidesByColumn(), [local, secondLocal]);
        assert.deepEqual(await single.sidesByColumn(), [remote]);
    });

    suite.test(ConnectedToServer, "a single local column uploads into the directory of the server", async ({application, fileGrid}) => {
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.openLocalMenu(localFile);
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");
        // A hidden side renders no items.
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a file dropped from the desktop on a single remote column is uploaded", async (fixture) => {
        const {application, fileGrid} = fixture;
        const desktopFile = fixture.inHome(localDirectory, desktopFileName);
        fs.writeFileSync(desktopFile, "desktop\n");
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.dropFromDesktop("remote", desktopFile);
        await confirmDialog(application).press("yes");

        await fileGrid.item(remote, desktopFileName).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a download from the menu goes to the local side that is shown", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();

        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");

        await fixture.waitForDownloadToSecondLocalSide();
    });

    suite.test(ConnectedToServer, "a file of the server is downloaded to the local side it is dropped on", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.item(remote, remoteFile).click();

        assert.equal(await fileGrid.item(remote, remoteFile).dragOnto(fileGrid.item(secondLocal, nestedFile)), "copy");
        await confirmDialog(application).press("yes");

        await fixture.waitForDownloadToSecondLocalSide();
    });

    suite.test(ConnectedToServer, "two local sides copy between each other and upload nothing", async (fixture) => {
        const {fileGrid} = fixture;
        await fileGrid.showOrigin(1, "local");
        await fileGrid.item(secondLocal, localDirectory).doubleClick();
        await fileGrid.item(secondLocal, nestedFile).waitForCount(1);

        await fileGrid.openLocalMenu(localFile);
        const labels = await fileGrid.menuLabels();
        assert.deepEqual(uploadEntries.filter((entry) => labels.includes(entry)), []);
        await fileGrid.chooseMenuEntry("Copy to Other Side");

        await fileGrid.item(secondLocal, localFile).waitForCount(1);
        assert.equal(fs.readFileSync(fixture.inHome(localDirectory, localFile), "utf8"), "local\n");
    });

    for (const [name, prepare, expected] of [
        ["opens the server next to a single local column", (grid: FileGrid) => grid.otherColumnButton(local).click(), [true, true]],
        ["opens the server in the right one of two local columns", (grid: FileGrid) => grid.showOrigin(1, "local"), [true, true, false]],
    ] as const) {
        suite.test(ConnectedToServer, `Reveal on Server ${name}`, async ({fileGrid, server}) => {
            await fileGrid.openRemoteInEditor(
                server.homeDirectory, remoteFile, `${server.user}@${server.host}:${server.homeDirectory}/${remoteFile}`,
            );
            await fileGrid.session.owner.page.element(".lm-TabBar-tabLabel", "File Explorer").click();
            await prepare(fileGrid);
            const fileTracking = await fileGrid.session.fileTracking();
            assert.ok(fileTracking !== null);

            await fileTracking.documentAction(remoteFile, "reveal-on-server");

            await fileGrid.item(remote, remoteFile).waitForCount(1);
            assert.deepEqual(await fileGrid.shownSides(), expected);
        });
    }
});
