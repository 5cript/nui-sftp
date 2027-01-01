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
import type {Application, Configuration, FileGrid, FtpServer, HeldBackendCalls, Home, Relay, Session, SshServer} from "../framework/index.ts";

/** The places of the sides in the page, in the order they were made. */
const local = 0;
const remote = 1;
const secondLocal = 2;

const testServer = "test server";
const localFile = "local.txt";
const localDirectory = "local folder";
/** Only in the local directory, tells its listing from the one of the home. */
const nestedFile = "nested.txt";
const remoteFile = "remote.txt";
const remoteDirectory = "remote folder";
const remoteArchive = "remote.txt.tar.gz";
const localArchive = "local.txt.tar.gz";
/** Longer than the context menu is wide. */
const longRemoteDirectory = "a directory with a name that is too long for a single line of the context menu";
const desktopFileName = "desktop.txt";
const relayedServer = "test server through a relay";
const remoteOnlyOnce = "Only one side can show the server.";
const notWhileConnectionLost = "Not available while the connection is lost.";
const uploadEntries = ["Upload", "Upload as Archive", "Upload and Watch"];
const synchronize = "Synchronize...";
const uploadAndWatch = "Upload and Watch";
const intoSelection = "Select one directory on the remote side to upload into it instead.";
const viewSettings = [
    ["fileGridLeftSideViewMode", "FileGrid local side view", local, remote],
    ["fileGridRightSideViewMode", "FileGrid remote side view", remote, local],
] as const;
const showHiddenFilesSetting = "setting-general-general-userInterface-showHiddenFilesLocally";

const localListing = "RpcFilesystem::listFiles";
const noDirectoryYet = "The other side has not opened a directory yet.";

const openDialogButtonSelector = "dialog[open] button";
const contextMenuEntrySelector = ".script-nui-popup-menu__item";
const sideSelector = ".nui-file-grid-side";
const pathInputSelector = ".nui-file-grid-path-bar input";
const nameDescending = "Name Descending";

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
        otherSessions: Record<string, (home: Home) => ReturnType<typeof sshSession>> = {},
    ): Promise<void> {
        this.server = server;
        await server.writeFile(`${server.homeDirectory}/${remoteFile}`, "remote\n");
        await server.run(["mkdir", `${server.homeDirectory}/${remoteDirectory}`]);
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            this.configure(configuration);
            configuration.sessions[testServer] = {...sessionOf(home), queueOptions: {startInPausedState: false}};
            for (const [name, otherSessionOf] of Object.entries(otherSessions))
                configuration.sessions[name] = {...otherSessionOf(home), queueOptions: {startInPausedState: false}};
        });
        fs.writeFileSync(this.inHome(localFile), "local\n");
        fs.mkdirSync(this.inHome(localDirectory));
        fs.writeFileSync(this.inHome(localDirectory, nestedFile), "nested\n");
        await trust(this.home);
        this.application = await this.startApplication({home: this.home});
    }

    /** Changes the configuration the application starts with. */
    protected configure(_configuration: Configuration): void {}

    async openSession(): Promise<Session> {
        await this.application.sessionConfigurations.select(testServer);
        return this.application.connect();
    }

    /** Opens the session in one more tab, resolves with its file explorer once both sides list their files. */
    async connect(): Promise<FileGrid> {
        return this.listedFileGrid(await this.openSession());
    }

    /** The file explorer of a session once both sides list their files. */
    protected async listedFileGrid(session: Session): Promise<FileGrid> {
        const fileGrid = await session.fileGrid();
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

    /** Holds back the calls of a function for files on the server, in the only session. */
    holdRemoteCalls(functionName: string): Promise<HeldBackendCalls> {
        return this.holdSessionCalls(`::sftp::${functionName}`);
    }

    /** Holds back the calls of the only function whose name ends like that. */
    holdSessionCalls(nameEnd: string): Promise<HeldBackendCalls> {
        return this.application.page.holdOnlyBackendCalls(nameEnd);
    }

    /** Opens the directory of the server and hides that side while the listing is still on its way. */
    async hideServerWhileItOpens(): Promise<HeldBackendCalls> {
        const listings = await this.beginOpeningRemoteDirectory();
        await this.fileGrid.otherColumnButton(local).click();
        await this.fileGrid.openLocalMenu(localFile);
        assert.equal(await this.fileGrid.transferTarget(), `Upload to ${this.remotePath(remoteDirectory)}`);
        return listings;
    }

    /** Begins to open the directory of the server, resolves while its listing is still on its way. */
    async beginOpeningRemoteDirectory(): Promise<HeldBackendCalls> {
        const listings = await this.holdRemoteCalls("listDirectory");
        await this.fileGrid.item(remote, remoteDirectory).doubleClick();
        await listings.waitForHeld(1);
        return listings;
    }

    /** Lets the listing of the directory fail, resolves once the user was told and agreed. */
    async failToOpenRemoteDirectory(listings: HeldBackendCalls): Promise<void> {
        await this.server.run(["rmdir", this.remotePath(remoteDirectory)]);
        await listings.release();
        await confirmDialog(this.application).press("ok");
    }

    /** Checks that the dialog says why nothing went to the directory, closes it. */
    async acceptRefusal(header: string, directory: string): Promise<void> {
        const dialog = confirmDialog(this.application);
        await dialog.waitUntilOpen();
        const refusal = await dialog.text();
        assert.ok(refusal.includes(header), refusal);
        assert.ok(refusal.includes(directory), refusal);
        await dialog.press("ok");
        assert.equal(await dialog.question(), null);
    }

    remotePath(...names: string[]): string {
        return [this.server.homeDirectory, ...names].join("/");
    }

    /** Changes a setting that has nothing to do with the columns, which saves all of them. */
    async saveAnotherSetting(): Promise<void> {
        const {application} = this;
        await application.settings.open();
        const loads = await application.sessionConfigurations.loads();
        await application.settings.toggle(showHiddenFilesSetting);
        await application.sessionConfigurations.waitForLoads(loads + 1);
        await application.settings.close();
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

/** The same, with an application that starts with Remote saved on the left. */
class ConnectedWithRemoteOnLeft extends ConnectedToServer {
    protected override configure(configuration: Configuration): void {
        configuration.uiOptions.fileGridRemoteOnLeft = true;
    }
}

class ConnectedToFtpServer extends ConnectedToServer {
    override async setup(): Promise<void> {
        const server = await this.startFtpServer({kind: "vsftpd"});
        await this.open(server, () => ftpSession(server), async () => {});
        this.fileGrid = await this.connect();
    }

    override async openSession(): Promise<Session> {
        const session = await this.application.sessions.beginConnect();
        await answerPasswordPrompt(this.application, this.server.password);
        await session.waitUntilOpen();
        return session;
    }
}

/** The same, with a second session on the server through a relay, so it can lose the server on its own. */
class ConnectedThroughRelay extends ConnectedToServer {
    relay!: Relay;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        this.relay = await this.startRelay(server);
        await this.open(server, (home) => sshSession(home, server), async (home) => {
            await trustHostKeys(home, server);
            await trustHostKeys(home, server, this.relay);
        }, {[relayedServer]: (home) => sshSession(home, server, this.relay)});
        this.fileGrid = await this.connect();
    }

    async connectThroughRelay(): Promise<FileGrid> {
        await this.application.sessionConfigurations.select(relayedServer);
        return this.listedFileGrid(await this.application.connect());
    }

    /** Takes the server away from the session and begins its reconnect, which waits at the relay. */
    async beginReconnect(session: Session): Promise<void> {
        await this.loseConnection(session);
        const connections = this.relay.connectionCount;
        await session.reconnect();
        await this.relay.waitForConnections(connections + 1);
    }

    /** Lets the reconnect through, resolves with the file explorer of the session that has its server back. */
    async finishReconnect(lost: Session): Promise<FileGrid> {
        const fileGrid = await this.letReconnectThrough(lost);
        await fileGrid.waitForRemoteListing();
        return fileGrid;
    }

    /** The same, without waiting for the directory of the server. */
    async letReconnectThrough(lost: Session): Promise<FileGrid> {
        this.relay.release();
        await lost.waitUntilReconnected();
        const fileGrid = await lost.fileGrid();
        assert.ok(fileGrid !== null);
        return fileGrid;
    }

    /** Takes the server away from a session and begins no reconnect. */
    async loseConnection(session: Session): Promise<void> {
        this.relay.hold();
        this.relay.drop();
        await session.waitForConnectionLoss();
    }

    async reconnect(session: Session): Promise<FileGrid> {
        await this.beginReconnect(session);
        return this.finishReconnect(session);
    }

    /** Opens the local directory in a side of the file explorer. */
    async openLocalDirectory(fileGrid: FileGrid, side: number): Promise<void> {
        await fileGrid.item(side, localDirectory).doubleClick();
        await fileGrid.item(side, nestedFile).waitForCount(1);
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

    suite.test(ConnectedToServer, "a column can show the server while the other one does", async ({fileGrid}) => {
        assert.equal(await fileGrid.originRefusal(0, "remote"), "");
    });

    suite.test(ConnectedToFtpServer, "a column says why it cannot show an FTP server while the other one does", async ({fileGrid}) => {
        assert.equal(await fileGrid.originRefusal(0, "remote"), remoteOnlyOnce);
        assert.equal(await fileGrid.originRefusal(1, "local"), "");

        await fileGrid.showOrigin(1, "local");

        assert.equal(await fileGrid.originRefusal(0, "remote"), "");
        assert.equal(await fileGrid.originRefusal(1, "remote"), "");
    });

    suite.test(ConnectedToServer, "a listing cut off by a lost connection is told once, and not after a later one came", async (fixture) => {
        const {application: {page}, fileGrid} = fixture;
        const dialog = confirmDialog(fixture.application);
        const cutOffListing = async (): Promise<void> => {
            const before = await page.evaluate<number>("globalThis.__noticeTimers.length");
            const listings = await page.holdFutureBackendCalls("::sftp::listDirectory");
            await fileGrid.item(remote, remoteFile).click();
            await page.press("F5");
            await listings.waitForHeld(1);
            await listings.answerFirst({success: false, error: "cut off", isGone: false, isConnectionLost: true});
            await page.waitFor(`globalThis.__noticeTimers.length > ${before}`, "the notice to be due later");
            await listings.release();
        };
        const letNoticeCome = () => page.evaluate("globalThis.__noticeTimers.at(-1)()");
        // The time until the notice is over when the test says so.
        await page.evaluate(`(() => {
            const {backend, frontend} = globalThis.nui_rpc;
            const setTimer = backend["Nui::setTimeout"];
            globalThis.__noticeTimers = [];
            backend["Nui::setTimeout"] = (responseId, milliseconds) => {
                if (milliseconds !== 5000)
                    return setTimer(responseId, milliseconds);
                const timer = 1000000 + globalThis.__noticeTimers.length;
                globalThis.__noticeTimers.push(() => frontend["Nui::timerCall_" + timer]({}));
                frontend[responseId](timer);
            };
        })()`);

        await cutOffListing();
        assert.equal(await dialog.question(), null);
        await letNoticeCome();
        await dialog.waitUntilOpen();
        assert.ok((await dialog.text()).includes("cut off"));
        await dialog.press("ok");

        await cutOffListing();
        await fixture.server.writeFile(fixture.remotePath("later.txt"), "later\n");
        await page.press("F5");
        await fileGrid.item(remote, "later.txt").waitForCount(1);
        await letNoticeCome();
        await page.nextFrames();
        assert.equal(await dialog.question(), null);
    });

    suite.test(ConnectedToFtpServer, "a directory of an FTP server that is gone gives way to its parent", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        await fileGrid.item(remote, remoteDirectory).doubleClick();
        await fileGrid.item(remote, remoteFile).waitForCount(0);
        await fileGrid.otherColumnButton(local).click();
        await server.run(["rmdir", fixture.remotePath(remoteDirectory)]);

        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, remoteFile).waitForCount(1);
        await fileGrid.item(remote, remoteDirectory).waitForCount(0);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(ConnectedToServer, "only a local and a remote side next to each other can be swapped", async ({fileGrid}) => {
        assert.ok(await fileGrid.offersSwap(0));

        await fileGrid.showOrigin(1, "local");
        assert.ok(!(await fileGrid.offersSwap(0)));

        await fileGrid.otherColumnButton(local).click();
        assert.ok(!(await fileGrid.offersSwap(0)));
    });

    suite.test(ConnectedToServer, "a picked origin stays in its session", async (fixture) => {
        const {fileGrid} = fixture;
        const other = await fixture.connect();
        await fileGrid.session.select();

        // Looks like swapped columns, but the user picked both origins.
        await fileGrid.showOrigin(1, "local");
        await fileGrid.showOrigin(0, "remote");

        assert.deepEqual(await other.originsByColumn(), ["local", "remote"]);
        assert.deepEqual(await (await fixture.connect()).originsByColumn(), ["local", "remote"]);

        await fixture.saveAnotherSetting();
        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);
    });

    suite.test(ConnectedWithRemoteOnLeft, "a picked origin stays where the saved order has Remote on the left", async (fixture) => {
        const {fileGrid} = fixture;
        assert.deepEqual(await fileGrid.originsByColumn(), ["remote", "local"]);

        await fileGrid.showOrigin(0, "local");
        await fileGrid.showOrigin(1, "remote");
        await fixture.saveAnotherSetting();

        assert.deepEqual(await fileGrid.originsByColumn(), ["local", "remote"]);
    });

    suite.test(ConnectedThroughRelay, "a session that reconnects during a swap has the new order and keeps picked origins", async (fixture) => {
        const {fileGrid} = fixture;
        const lost = await fixture.connectThroughRelay();
        await fixture.beginReconnect(lost.session);
        await fileGrid.session.select();
        await fileGrid.swapSides(0);

        const reconnected = await fixture.finishReconnect(lost.session);

        assert.deepEqual(await reconnected.originsByColumn(), ["remote", "local"]);
        await fileGrid.session.select();
        await fileGrid.showOrigin(0, "local");
        await fileGrid.showOrigin(1, "remote");
        await fixture.saveAnotherSetting();
        assert.deepEqual(await fileGrid.originsByColumn(), ["local", "remote"]);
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

        await single.session.select();
        await single.otherColumnButton(remote).click();
        assert.deepEqual(await single.sidesByColumn(), [remote, local]);
    });

    suite.test(ConnectedToServer, "keys go on in the side whose menu swapped the columns", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.item(remote, remoteFile).click();
        await application.page.press("Control+c");

        await fileGrid.swapSides(0);
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fileGrid.item(local, remoteFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "keys go on in the side of a picked origin", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.otherColumnButton(remote).click();
        await fileGrid.item(remote, remoteFile).click();
        await application.page.press("Control+c");

        await fileGrid.showOrigin(0, "local");
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fileGrid.item(local, remoteFile).waitForCount(1);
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

    suite.test(ConnectedToServer, "a single remote column downloads into the directory of the hidden local side", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");
        await fileGrid.otherColumnButton(remote).click();

        await fixture.waitForDownloadToSecondLocalSide();
    });

    suite.test(ConnectedToServer, "a single column downloads into the local side it showed before", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.showOrigin(0, "local");
        assert.deepEqual(await fileGrid.sidesByColumn(), [local, secondLocal]);
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.showOrigin(0, "remote");
        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.inHome()}`);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");
        await fileGrid.otherColumnButton(remote).click();

        assert.deepEqual(await fileGrid.sidesByColumn(), [remote, local]);
        await fileGrid.item(local, remoteFile).waitForCount(1);
        assert.ok(!fs.existsSync(fixture.inHome(localDirectory, remoteFile)));
    });

    suite.test(ConnectedToServer, "a single column goes back to the local side that got the download", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.otherColumnButton(remote).click();
        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");

        await fileGrid.showOrigin(0, "local");

        assert.deepEqual(await fileGrid.sidesByColumn(), [secondLocal]);
        await fixture.waitForDownloadToSecondLocalSide();
        await fileGrid.otherColumnButton(secondLocal).click();
        assert.deepEqual(await fileGrid.sidesByColumn(), [secondLocal, remote]);
    });

    suite.test(ConnectedToServer, "a directory selected on the hidden server takes no upload", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.item(remote, remoteDirectory).click();
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.openLocalMenu(localFile);
        await fileGrid.chooseMenuEntry("Upload and Watch");
        await confirmDialog(application).press("yes");
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "the menu of a single local column names the directory of the server", async ({fileGrid, server}) => {
        await fileGrid.item(remote, remoteDirectory).doubleClick();
        await fileGrid.item(remote, remoteFile).waitForCount(0);
        await fileGrid.openLocalMenu(localFile);
        assert.equal(await fileGrid.transferTarget(), null);
        await fileGrid.session.owner.page.press("Escape");

        await fileGrid.otherColumnButton(local).click();
        await fileGrid.openLocalMenu(localFile);

        assert.equal(await fileGrid.transferTarget(), `Upload to ${server.homeDirectory}/${remoteDirectory}`);
    });

    suite.test(ConnectedToServer, "the menu of a single column shows the whole path of a long directory", async ({fileGrid, server}) => {
        await server.run(["mkdir", `${server.homeDirectory}/${remoteDirectory}/${longRemoteDirectory}`]);
        await fileGrid.item(remote, remoteDirectory).doubleClick();
        await fileGrid.item(remote, longRemoteDirectory).doubleClick();
        await fileGrid.item(remote, longRemoteDirectory).waitForCount(0);
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.openLocalMenu(localFile);

        assert.equal(await fileGrid.transferTarget(), `Upload to ${server.homeDirectory}/${remoteDirectory}/${longRemoteDirectory}`);
        assert.ok(await fileGrid.showsWholeTransferTarget());
    });

    suite.test(ConnectedToServer, "the menu of a single remote column names the directory of the hidden local side", async (fixture) => {
        const {fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), null);
        await fileGrid.session.owner.page.press("Escape");

        await fileGrid.otherColumnButton(remote).click();
        await fileGrid.openRemoteMenu(remoteFile);

        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.inHome(localDirectory)}`);
    });

    suite.test(ConnectedToServer, "Upload and Watch offers a selection on the server only while the server is shown", async ({fileGrid, server}) => {
        await fileGrid.openLocalMenu(localFile);
        const shownHint = await fileGrid.menuEntryHint(uploadAndWatch);
        assert.ok(shownHint?.includes(intoSelection), `the hint offers the selection: ${shownHint}`);
        await fileGrid.session.owner.page.press("Escape");
        await fileGrid.item(remote, remoteDirectory).click();

        await fileGrid.otherColumnButton(local).click();
        await fileGrid.openLocalMenu(localFile);

        const hiddenHint = (await fileGrid.menuEntryHint(uploadAndWatch)) ?? "";
        assert.ok(hiddenHint.startsWith(`Uploads it to ${server.homeDirectory} and`), `the hint names the home: ${hiddenHint}`);
        assert.ok(!hiddenHint.includes("remote side"), `the hint leaves out the selection: ${hiddenHint}`);
    });

    suite.test(ConnectedToServer, "Synchronize asks for both sides while there is one column", async ({fileGrid}) => {
        await fileGrid.item(remote, remoteDirectory).click();
        await fileGrid.item(local, localDirectory).click();

        await fileGrid.otherColumnButton(local).click();
        await fileGrid.openLocalMenu(localDirectory);
        assert.equal(await fileGrid.disabledMenuEntryHint(synchronize), "Show both sides to synchronize.");
        await fileGrid.session.owner.page.press("Escape");

        await fileGrid.showOrigin(0, "remote");
        await fileGrid.openRemoteMenu(remoteDirectory);
        assert.equal(await fileGrid.disabledMenuEntryHint(synchronize), "Show both sides to synchronize.");
    });

    suite.test(ConnectedToServer, "Synchronize says that two local sides cannot be synchronized", async ({fileGrid}) => {
        await fileGrid.showOrigin(1, "local");
        await fileGrid.item(secondLocal, localDirectory).click();

        await fileGrid.openLocalMenu(localDirectory);

        assert.equal(await fileGrid.disabledMenuEntryHint(synchronize), "Only a local and a remote side can be synchronized.");
    });

    for (const [setting, name, changed, other] of viewSettings) {
        suite.test(ConnectedToServer, `the setting "${name}" stays with its side after a swap`, async ({application, fileGrid}) => {
            const settingId = `setting-general-general-userInterface-${setting}`;
            await fileGrid.swapSides(0);

            await application.settings.open();
            const text = await application.settings.textOf(settingId);
            assert.ok(text.includes(name), `the setting has its name: ${text}`);
            await application.settings.choose(settingId, "Tiles");
            await application.settings.close();

            await fileGrid.tilesView(changed).waitForCount(1);
            assert.equal(await fileGrid.tilesView(other).count(), 0);
        });
    }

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

    suite.test(ConnectedToServer, "a download as an archive goes to the local side that is shown", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();

        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download as Archive");
        await application.page.element(openDialogButtonSelector, "Ok").click();

        await fileGrid.item(secondLocal, remoteArchive).waitForCount(1);
        assert.ok(!fs.existsSync(fixture.inHome(remoteArchive)));
    });

    suite.test(ConnectedToServer, "a single remote column downloads an archive into the directory its menu names", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.inHome(localDirectory)}`);
        await fileGrid.chooseMenuEntry("Download as Archive");
        await application.page.element(openDialogButtonSelector, "Ok").click();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.item(secondLocal, remoteArchive).waitForCount(1);
        assert.ok(!fs.existsSync(fixture.inHome(remoteArchive)));
    });

    suite.test(ConnectedToServer, "a single local column uploads an archive into the directory its menu names", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        await fileGrid.item(remote, remoteDirectory).doubleClick();
        await fileGrid.item(remote, remoteFile).waitForCount(0);
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.openLocalMenu(localFile);
        assert.equal(await fileGrid.transferTarget(), `Upload to ${server.homeDirectory}/${remoteDirectory}`);
        await fileGrid.chooseMenuEntry("Upload as Archive");
        await application.page.element(openDialogButtonSelector, "Ok").click();
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localArchive).waitForCount(1);
    });

    suite.test(ConnectedToServer, "an upload goes to the directory the hidden server is still opening", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await fixture.hideServerWhileItOpens();

        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).waitUntilOpen();
        assert.ok((await confirmDialog(application).text()).includes(fixture.remotePath(remoteDirectory)));
        await confirmDialog(application).press("yes");
        await listings.release();
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localFile).waitForCount(1);
        assert.equal(await fileGrid.item(remote, remoteFile).count(), 0);
    });

    suite.test(ConnectedToServer, "an archive goes to the directory the hidden server is still opening", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await fixture.hideServerWhileItOpens();

        await fileGrid.chooseMenuEntry("Upload as Archive");
        await application.page.element(openDialogButtonSelector, "Ok").click();
        await listings.release();
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localArchive).waitForCount(1);
        assert.equal(await fileGrid.item(remote, remoteFile).count(), 0);
    });

    suite.test(ConnectedToServer, "no archive goes anywhere when the hidden server cannot open the directory", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const listings = await fixture.hideServerWhileItOpens();
        await fileGrid.chooseMenuEntry("Upload as Archive");
        await fixture.failToOpenRemoteDirectory(listings);
        await application.page.element(openDialogButtonSelector, "Ok").click();

        await fixture.acceptRefusal("Archive Upload Failed", fixture.remotePath(remoteDirectory));
        await fileGrid.openLocalMenu(localFile);
        assert.equal(await fileGrid.transferTarget(), `Upload to ${server.homeDirectory}`);
    });

    suite.test(ConnectedToServer, "the question of an upload ends when the hidden server cannot open the directory", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const listings = await fixture.hideServerWhileItOpens();
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).waitUntilOpen();
        const question = await confirmDialog(application).question();
        // The first thing an upload does once the user agreed.
        const checks = await fixture.holdRemoteCalls("existsBatch");
        await server.run(["rmdir", fixture.remotePath(remoteDirectory)]);

        await listings.release();
        await application.page.element(openDialogButtonSelector, "Ok").waitForCount(1);

        assert.notEqual(await confirmDialog(application).question(), question);
        assert.ok((await confirmDialog(application).text()).includes("Failed to List Directory"));
        await confirmDialog(application).press("ok");
        assert.equal(await confirmDialog(application).question(), null);
        assert.deepEqual(await checks.heldArguments(), []);
    });

    suite.test(ConnectedToServer, "with both columns shown an upload goes to the directory the server is still opening", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await fixture.beginOpeningRemoteDirectory();

        await fileGrid.openLocalMenu(localFile);
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");
        await listings.release();

        await fileGrid.item(remote, localFile).waitForCount(1);
        assert.equal(await fileGrid.item(remote, remoteFile).count(), 0);
    });

    suite.test(ConnectedToServer, "a watched upload goes to the directory the hidden server is still opening", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await fixture.hideServerWhileItOpens();

        await fileGrid.chooseMenuEntry(uploadAndWatch);
        await confirmDialog(application).press("yes");
        await listings.release();
        await fileGrid.otherColumnButton(local).click();

        await fileGrid.item(remote, localFile).waitForCount(1);
        assert.equal(await fileGrid.item(remote, remoteFile).count(), 0);
    });

    for (const [columns, begin] of [
        ["a hidden server", (fixture: ConnectedToServer) => fixture.hideServerWhileItOpens()],
        // The directory is still the selected one, so the upload goes into the selection.
        ["both columns shown", async (fixture: ConnectedToServer) => {
            const listings = await fixture.beginOpeningRemoteDirectory();
            await fixture.fileGrid.openLocalMenu(localFile);
            return listings;
        }],
    ] as const) {
        suite.test(ConnectedToServer, `a watched upload is not offered again after the directory failed to open, with ${columns}`, async (fixture) => {
            const checks = await fixture.holdSessionCalls("::checkUploadAndWatch");
            const listings = await begin(fixture);
            await fixture.fileGrid.chooseMenuEntry(uploadAndWatch);
            await checks.waitForHeld(1);
            await fixture.failToOpenRemoteDirectory(listings);

            await checks.release();

            await fixture.acceptRefusal("Cannot Upload and Watch", fixture.remotePath(remoteDirectory));
        });
    }

    suite.test(ConnectedToServer, "uploads do not create a directory that failed to open", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        // Several items, a single file never creates its directory.
        await fileGrid.item(local, localDirectory).click();
        await application.page.press("Control+a");
        const checks = await fixture.holdRemoteCalls("existsBatch");
        const listings = await fixture.beginOpeningRemoteDirectory();
        await fileGrid.item(local, localFile).rightClick();
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");
        await checks.waitForHeld(1);
        await fixture.failToOpenRemoteDirectory(listings);

        await checks.release();

        await fixture.acceptRefusal("File Transfer Failed", fixture.remotePath(remoteDirectory));
        assert.ok(!(await server.run(["ls", server.homeDirectory])).includes(remoteDirectory));
    });

    suite.test(ConnectedToServer, "an upload the user agreed to goes on when they open another directory", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        await server.run(["mkdir", fixture.remotePath(remoteDirectory, longRemoteDirectory)]);
        await fileGrid.item(remote, remoteDirectory).doubleClick();
        await fileGrid.item(remote, longRemoteDirectory).waitForCount(1);
        const checks = await fixture.holdRemoteCalls("existsBatch");
        await fileGrid.openLocalMenu(localFile);
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");
        await checks.waitForHeld(1);

        await fileGrid.item(remote, longRemoteDirectory).doubleClick();
        await fileGrid.item(remote, longRemoteDirectory).waitForCount(0);
        await checks.release();
        await fileGrid.item(remote, "..").doubleClick();

        await fileGrid.item(remote, localFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a file dropped from the desktop goes to the files on screen while another directory opens", async (fixture) => {
        const {application, fileGrid} = fixture;
        const desktopFile = fixture.inHome(localDirectory, desktopFileName);
        fs.writeFileSync(desktopFile, "desktop\n");
        const listings = await fixture.beginOpeningRemoteDirectory();

        await fileGrid.dropFromDesktop("remote", desktopFile);
        await confirmDialog(application).press("yes");
        await listings.release();
        await fileGrid.item(remote, remoteFile).waitForCount(0);
        await fileGrid.item(remote, "..").doubleClick();

        await fileGrid.item(remote, desktopFileName).waitForCount(1);
    });

    suite.test(ConnectedToServer, "no archive is downloaded into a local directory that failed to open", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await application.page.holdBackendCalls(localListing);
        await fileGrid.item(local, localDirectory).doubleClick();
        await listings.waitForHeld(1);
        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download as Archive");
        fs.rmSync(fixture.inHome(localDirectory), {recursive: true});
        await listings.release();
        await confirmDialog(application).press("ok");

        await application.page.element(openDialogButtonSelector, "Ok").click();

        await fixture.acceptRefusal("Archive Download Failed", fixture.inHome(localDirectory));
        assert.ok(!fs.existsSync(fixture.inHome(localDirectory)));
    });

    suite.test(ConnectedToServer, "downloads go to the directory the hidden local side is still opening", async (fixture) => {
        const {application, fileGrid} = fixture;
        const listings = await application.page.holdBackendCalls(localListing);
        await fileGrid.item(local, localDirectory).doubleClick();
        await listings.waitForHeld(1);
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.inHome(localDirectory)}`);
        await fileGrid.chooseMenuEntry("Download as Archive");
        await application.page.element(openDialogButtonSelector, "Ok").click();
        await fileGrid.openRemoteMenu(remoteFile);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");
        await listings.release();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.item(local, remoteArchive).waitForCount(1);
        await fileGrid.item(local, remoteFile).waitForCount(1);
        assert.ok(!fs.existsSync(fixture.inHome(remoteArchive)));
        assert.ok(!fs.existsSync(fixture.inHome(remoteFile)));
    });

    suite.test(ConnectedToServer, "downloads wait for the first directory of the hidden local side", async (fixture) => {
        const {application} = fixture;
        const homes = await application.page.holdBackendCalls("RpcFilesystem::getHome");
        const listings = await application.page.holdBackendCalls(localListing);
        const fileGrid = await (await fixture.openSession()).fileGrid();
        assert.ok(fileGrid !== null);
        await fileGrid.waitForRemoteListing();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), null);
        for (const entry of ["Download", "Download as Archive"])
            assert.equal(await fileGrid.disabledMenuEntryHint(entry), noDirectoryYet);
        await application.page.press("Escape");

        // Its place is known before its files are.
        await homes.release();
        await listings.waitForHeld(1);
        await fileGrid.openRemoteMenu(remoteFile);
        assert.equal(await fileGrid.transferTarget(), `Download to ${fixture.home.directory}`);
        await fileGrid.chooseMenuEntry("Download");
        await confirmDialog(application).press("yes");
        await listings.release();
        await fileGrid.otherColumnButton(remote).click();

        await fileGrid.item(local, remoteFile).waitForCount(1);
    });

    suite.test(ConnectedToServer, "a file of the server is pasted into the local side with the focus", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();
        await fileGrid.item(remote, remoteFile).click();
        await application.page.press("Control+c");

        await fileGrid.item(secondLocal, nestedFile).click();
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fixture.waitForDownloadToSecondLocalSide();
    });

    suite.test(ConnectedToServer, "a second local side uploads its own files", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.showServerNextToSecondLocalSide();

        await fileGrid.item(secondLocal, nestedFile).click();
        await fileGrid.item(secondLocal, nestedFile).rightClick();
        await fileGrid.chooseMenuEntry("Upload");
        await confirmDialog(application).press("yes");

        await fileGrid.item(remote, nestedFile).waitForCount(1);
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

new Suite("The file explorer of a session that loses its server").define((suite) => {
    suite.test(ConnectedThroughRelay, "a reconnect brings back a single column and the directory of the hidden side", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await fixture.openLocalDirectory(lost, local);
        await lost.otherColumnButton(remote).click();

        const reconnected = await fixture.reconnect(lost.session);

        assert.deepEqual(await reconnected.sidesByColumn(), [remote]);
        await reconnected.item(remote, remoteFile).waitForCount(1);
        await reconnected.otherColumnButton(remote).click();
        assert.deepEqual(await reconnected.sidesByColumn(), [local, remote]);
        await reconnected.item(local, nestedFile).waitForCount(1);
    });

    suite.test(ConnectedThroughRelay, "a reconnect brings back two local sides and the directory of each side", async (fixture) => {
        await fixture.server.writeFile(fixture.remotePath(remoteDirectory, "inside.txt"), "inside\n");
        const lost = await fixture.connectThroughRelay();
        await lost.item(remote, remoteDirectory).doubleClick();
        await lost.item(remote, "inside.txt").waitForCount(1);
        await lost.showOrigin(1, "local");
        await fixture.openLocalDirectory(lost, secondLocal);

        const reconnected = await fixture.reconnect(lost.session);

        assert.deepEqual(await reconnected.sidesByColumn(), [local, secondLocal]);
        await reconnected.item(local, localFile).waitForCount(1);
        await reconnected.item(secondLocal, nestedFile).waitForCount(1);
        await reconnected.showOrigin(0, "remote");
        await reconnected.item(remote, "inside.txt").waitForCount(1);
    });

    suite.test(ConnectedThroughRelay, "a local directory that is gone after a reconnect gives way to its parent", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await fixture.openLocalDirectory(lost, local);
        await fixture.beginReconnect(lost.session);
        fs.rmSync(fixture.inHome(localDirectory), {recursive: true});

        const reconnected = await fixture.finishReconnect(lost.session);

        await reconnected.item(local, localFile).waitForCount(1);
        assert.equal(await confirmDialog(fixture.application).question(), null);
    });

    suite.test(ConnectedThroughRelay, "a reconnect saves no setting for a side it brings back", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await lost.showOrigin(1, "local");
        await lost.item(secondLocal, localFile).waitForCount(1);
        await lost.item(local, localFile).click();
        await application.page.press("Control+h");

        const reconnected = await fixture.reconnect(lost.session);

        await reconnected.item(secondLocal, localFile).waitForCount(1);
        // This is saved after anything the reconnect would have saved.
        await fixture.saveAnotherSetting();
        assert.equal(fixture.home.readConfiguration().uiOptions.showHiddenFilesOnSecondLocalSide ?? null, null);
    });

    suite.test(ConnectedThroughRelay, "what the local side does while the session reconnects is kept", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await fixture.beginReconnect(lost.session);
        await fixture.openLocalDirectory(lost, local);
        await lost.otherColumnButton(local).click();

        const reconnected = await fixture.finishReconnect(lost.session);

        assert.deepEqual(await reconnected.sidesByColumn(), [local]);
        await reconnected.item(local, nestedFile).waitForCount(1);
    });

    suite.test(ConnectedThroughRelay, "a reconnect brings back how each side shows its files and the width of the columns", async (fixture) => {
        const {application, fileGrid} = fixture;
        const hiddenFile = ".settings";
        fs.writeFileSync(fixture.inHome(hiddenFile), "hidden\n");
        const earlierFile = "earlier.txt";
        await fixture.server.writeFile(fixture.remotePath(earlierFile), "earlier\n");
        const lost = await fixture.connectThroughRelay();
        await lost.item(local, localFile).click();
        await application.page.press("Control+h");
        await lost.item(local, hiddenFile).waitForCount(1);
        await lost.chooseOrder(remote, nameDescending);
        await lost.chooseView(remote, "Tiles");
        await lost.tileName(remote, remoteFile).waitForCount(1);
        const names = await lost.tileNames(remote);
        assert.ok(names.indexOf(remoteFile) < names.indexOf(earlierFile), `sorted from Z to A: ${names}`);
        const placesBefore = [await lost.showsPlaces(local), await lost.showsPlaces(remote)];
        await lost.togglePlaces(local);
        assert.equal(await lost.showsPlaces(local), !placesBefore[0]);
        const evenWidths = await lost.widths();
        await lost.moveDivider(-150);
        const widths = await lost.widths();
        assert.notDeepEqual(widths, evenWidths);

        // Another session has its own setting and leaves it saved: nothing hidden is shown.
        await fileGrid.session.select();
        await fileGrid.item(local, localFile).click();
        await application.page.press("F5");
        await application.page.press("Control+h");
        await fileGrid.item(local, hiddenFile).waitForCount(1);
        await application.page.press("Control+h");
        await fileGrid.item(local, hiddenFile).waitForCount(0);
        await lost.session.select();

        const reconnected = await fixture.reconnect(lost.session);

        await reconnected.tileName(remote, remoteFile).waitForCount(1);
        assert.deepEqual(await reconnected.tileNames(remote), names);
        await reconnected.item(local, hiddenFile).waitForCount(1);
        assert.deepEqual(
            [await reconnected.showsPlaces(local), await reconnected.showsPlaces(remote)],
            [!placesBefore[0], placesBefore[1]],
        );
        assert.deepEqual(await reconnected.widths(), widths);
    });

    suite.test(ConnectedThroughRelay, "the directory of the server survives a second loss before it was listed", async (fixture) => {
        const {application} = fixture;
        await fixture.server.writeFile(fixture.remotePath(remoteDirectory, "inside.txt"), "inside\n");
        const lost = await fixture.connectThroughRelay();
        await lost.item(remote, remoteDirectory).doubleClick();
        await lost.item(remote, "inside.txt").waitForCount(1);
        await fixture.beginReconnect(lost.session);
        const listings = await application.page.holdFutureBackendCalls("::sftp::listDirectory");
        const lostAgain = await fixture.letReconnectThrough(lost.session);
        await listings.waitForHeld(1);
        // The server gets the question and goes away before it answers.
        fixture.relay.hold();
        await listings.release();
        await fixture.loseConnection(lostAgain.session);
        assert.equal(await confirmDialog(application).question(), null);

        const reconnected = await fixture.reconnect(lostAgain.session);

        await reconnected.item(remote, "inside.txt").waitForCount(1);
    });

    for (const [entry, dialog] of [["Delete", "a question"], ["Rename", "a prompt"]] as const) {
        suite.test(ConnectedThroughRelay, `${dialog} of the local side ends with the session it belongs to`, async (fixture) => {
            const {page} = fixture.application;
            const lost = await fixture.connectThroughRelay();
            await fixture.beginReconnect(lost.session);
            await lost.openLocalMenu(localFile);
            await lost.chooseMenuEntry(entry);
            const buttons = page.element(openDialogButtonSelector);
            await page.waitFor(`document.querySelector("dialog[open]") !== null`, dialog);
            assert.ok((await buttons.count()) > 0);

            const reconnected = await fixture.finishReconnect(lost.session);

            await buttons.waitForCount(0);
            await reconnected.item(local, localFile).waitForCount(1);
            assert.ok(fs.existsSync(fixture.inHome(localFile)));
        });
    }

    suite.test(ConnectedThroughRelay, "the question of another session stays open over a reconnect", async (fixture) => {
        const {application, fileGrid} = fixture;
        const lost = await fixture.connectThroughRelay();
        await fixture.beginReconnect(lost.session);
        await fileGrid.session.select();
        await fileGrid.item(local, localFile).click();
        await application.page.press("Delete");
        await confirmDialog(application).waitUntilOpen();

        await fixture.finishReconnect(lost.session);

        await confirmDialog(application).press("yes");
        await fileGrid.item(local, localFile).waitForCount(0);
        assert.ok(!fs.existsSync(fixture.inHome(localFile)));
    });

    suite.test(ConnectedThroughRelay, "an open menu closes when the connection is lost", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await lost.openLocalMenu(localFile);
        assert.ok((await lost.menuLabels()).includes("Upload"));

        await fixture.loseConnection(lost.session);

        await fixture.application.page.element(contextMenuEntrySelector).waitForCount(0);
    });

    suite.test(ConnectedThroughRelay, "the question about an archive closes when the connection is lost", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await lost.openLocalMenu(localFile);
        await lost.chooseMenuEntry("Upload as Archive");
        const ok = application.page.element(openDialogButtonSelector, "Ok");
        await ok.waitForCount(1);

        await fixture.loseConnection(lost.session);

        await ok.waitForCount(0);
    });

    suite.test(ConnectedThroughRelay, "a side of the server that is shown again asks nothing while the connection is lost", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await lost.otherColumnButton(local).click();
        await fixture.loseConnection(lost.session);
        const listings = await application.page.holdFutureBackendCalls("::sftp::listDirectory");

        await lost.otherColumnButton(local).click();
        assert.deepEqual(await lost.sidesByColumn(), [local, remote]);

        // This is listed after anything the server would have been asked for.
        await fixture.openLocalDirectory(lost, local);
        assert.equal(await listings.heldCount(), 0);
        assert.equal(await confirmDialog(application).question(), null);
    });

    suite.test(ConnectedThroughRelay, "a lost connection blocks the side of the server until the reconnect", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await fixture.loseConnection(lost.session);

        await lost.waitForBlocked(remote, true);
        assert.equal(await lost.isBlocked(local), false);
        await lost.session.reconnect();

        const reconnected = await fixture.finishReconnect(lost.session);
        assert.equal(await reconnected.isBlocked(remote), false);
        await reconnected.openLocalMenu(localFile);
        await reconnected.chooseMenuEntry("Upload");
        await confirmDialog(fixture.application).press("yes");
        await reconnected.item(remote, localFile).waitForCount(1);
    });

    suite.test(ConnectedThroughRelay, "a directory that was being listed when the connection was lost shows no error", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        fixture.relay.hold();
        await lost.item(remote, remoteDirectory).doubleClick();
        // The suggestions for what is typed list a directory as well.
        await lost.element.element(sideSelector).at(remote).element(pathInputSelector).click();
        await fixture.application.page.type("/");
        await fixture.relay.waitForHeldBack(2);

        await fixture.loseConnection(lost.session);

        assert.equal(await confirmDialog(fixture.application).question(), null);
        await lost.item(remote, remoteDirectory).waitForCount(1);
    });

    suite.test(ConnectedThroughRelay, "no column can start to show a server that is lost", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await lost.showOrigin(1, "local");

        await fixture.loseConnection(lost.session);

        assert.equal(await lost.originRefusal(0, "remote"), notWhileConnectionLost);
        assert.equal(await lost.originRefusal(1, "remote"), notWhileConnectionLost);
    });

    suite.test(ConnectedThroughRelay, "the local menu refuses what needs the server while the connection is lost", async (fixture) => {
        const lost = await fixture.connectThroughRelay();
        await lost.item(remote, remoteFile).click();
        await fixture.application.page.press("Control+c");
        await fixture.loseConnection(lost.session);

        await lost.openLocalMenu(localDirectory);

        for (const entry of [...uploadEntries, synchronize, "Paste"])
            assert.equal(await lost.disabledMenuEntryHint(entry), notWhileConnectionLost, entry);
    });

    suite.test(ConnectedThroughRelay, "a file from the desktop is not uploaded while the connection is lost", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await fixture.loseConnection(lost.session);

        await lost.dropFromDesktop("remote", fixture.inHome(localFile));

        await confirmDialog(application).waitUntilOpen();
        assert.ok((await confirmDialog(application).text()).includes(notWhileConnectionLost));
    });

    suite.test(ConnectedThroughRelay, "the question about an upload closes when the connection is lost", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await lost.openLocalMenu(localFile);
        await lost.chooseMenuEntry("Upload");
        await confirmDialog(application).waitUntilOpen();

        await fixture.loseConnection(lost.session);

        await application.page.waitFor(`document.querySelector("dialog[open] [data-test-question]") === null`, "no question");
    });

    suite.test(ConnectedThroughRelay, "local files are copied and deleted while the connection is lost", async (fixture) => {
        const {application} = fixture;
        const lost = await fixture.connectThroughRelay();
        await lost.showOrigin(1, "local");
        await fixture.openLocalDirectory(lost, secondLocal);
        await fixture.loseConnection(lost.session);

        await lost.openLocalMenu(localFile);
        await lost.chooseMenuEntry("Copy to Other Side");
        await lost.item(secondLocal, localFile).waitForCount(1);
        assert.equal(fs.readFileSync(fixture.inHome(localDirectory, localFile), "utf8"), "local\n");

        await lost.openLocalMenu(localDirectory);
        await lost.chooseMenuEntry("Delete");
        await confirmDialog(application).press("yes");
        await lost.item(local, localDirectory).waitForCount(0);
        assert.equal(fs.existsSync(fixture.inHome(localDirectory)), false);
    });
});
