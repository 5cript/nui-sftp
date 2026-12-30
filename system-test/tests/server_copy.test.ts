// Copies and moves within the server of a session, whose content does not pass through this computer.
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
import type {Application, ConfirmButton, FileGrid, FtpServer, HeldFutureCalls, OperationQueue, SshServer} from "../framework/index.ts";

const sessionName = "test server";
const remote = 1;
const file = "file.txt";
const fileContent = "file\n";
const directory = "folder";
const innerFile = "inner.txt";
const innerContent = "inner\n";
const target = "target";
const duplicate = "file (copy).txt";
/** On another file system than the home of the user, with a file of its own. */
const otherFileSystem = "/dev/shm";
const otherFile = "other.txt";
const addCopyCall = "::sftp::addCopy";
const capabilitiesCall = "::sftp::capabilities";
const capabilitiesWaitMilliseconds = 10_000;
/** It is measured for a frame before, a click then does not close it. */
const menuInPlaceSelector = ".script-nui-popup-menu:not(.script-nui-popup-menu--measuring)";
const menuItemSelector = ".script-nui-popup-menu__item";
const notSaidYet = "The server has not said yet whether it can move and copy files.";
const cannotCopy = "This server cannot copy files itself.";
const completedCardSelector = ".opq-card.opq-completed";
const partialSuccessCardSelector = ".opq-card.opq-partial-success";
const failedCardSelector = ".opq-card.opq-failed";
const routeSelector = ".opq-route-segment";
const pathInputSelector = ".nui-file-grid-path-bar input";
const countSelector = `${partialSuccessCardSelector} .opq-status-count`;
const errorButtonSelector = `${failedCardSelector} .opq-cancel-btn`;

/** An application with a session on an SSH server that has a file, a directory with a file, and an empty directory. */
class ConnectedToServer extends Fixture {
    application!: Application;
    fileGrid!: FileGrid;
    queue!: OperationQueue;
    server!: SshServer | FtpServer;
    localHome!: string;
    protected readonly copiesFiles: boolean = true;

    /** Runs before the session connects. */
    protected async beforeConnect(): Promise<void> {}

    override async setup(): Promise<void> {
        const server = await this.startSshServer({copiesFiles: this.copiesFiles});
        this.server = server;
        await this.fillServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {...sshSession(home, server), queueOptions: this.queueOptions};
        });
        this.localHome = home.directory;
        await trustHostKeys(home, server);
        this.application = await this.startApplication({home});
        await this.beforeConnect();
        const session = await this.application.connect();
        this.fileGrid = (await session.fileGrid())!;
        this.queue = (await session.operationQueue())!;
        await this.fileGrid.waitForRemoteListing();
    }

    protected get queueOptions(): {startInPausedState: boolean; autoRemoveCompletedOperations: boolean} {
        return {startInPausedState: false, autoRemoveCompletedOperations: false};
    }

    protected async fillServer(): Promise<void> {
        await this.server.writeFile(this.onServer(file), fileContent);
        await this.server.run(["mkdir", this.onServer(directory), this.onServer(target)]);
        await this.server.writeFile(this.onServer(directory, innerFile), innerContent);
        await this.server.writeFile(`${otherFileSystem}/${otherFile}`, "other\n");
    }

    onServer(...names: string[]): string {
        return [this.server.homeDirectory, ...names].join("/");
    }

    async textOnServer(...names: string[]): Promise<string> {
        return (await this.server.readFile(this.onServer(...names))).toString("utf8");
    }

    async exists(absolutePath: string): Promise<boolean> {
        const answer = await this.server.run(["sh", "-c", 'if [ -e "$1" ]; then echo yes; fi', "sh", absolutePath]);
        return answer.toString("utf8").includes("yes");
    }

    /** Selects several items of the remote side. */
    async select(...names: string[]): Promise<void> {
        const [first, ...others] = names;
        await this.fileGrid.remoteItem(first!).click();
        for (const name of others) {
            const {x, y} = await this.fileGrid.remoteItem(name).actionPoint("click");
            await this.application.page.clickAt(x, y, "left", ["Control"]);
        }
    }

    /** Puts an item of the remote side on the clipboard with the keyboard. */
    async take(name: string, key: "c" | "x"): Promise<void> {
        await this.fileGrid.remoteItem(name).click();
        await this.application.page.press(`Control+${key}`);
    }

    /** Pastes with the keyboard while an item of the remote side is selected, into it when it is a directory. */
    async pasteOnto(name: string): Promise<void> {
        await this.fileGrid.remoteItem(name).click();
        await this.application.page.press("Control+v");
    }

    /** Waits until the menu of the remote side offers to cut. */
    async waitUntilItMoves(): Promise<void> {
        const deadline = Date.now() + capabilitiesWaitMilliseconds;
        let refusal: string | null = "not asked yet";
        while (refusal) {
            assert.ok(Date.now() < deadline, refusal);
            await this.fileGrid.openRemoteMenu(file);
            refusal = await this.fileGrid.menuEntryHint("Cut");
            await this.closeMenu();
        }
    }

    /** Clicks outside of the open menu, which closes it. */
    async closeMenu(): Promise<void> {
        await this.application.page.element(menuInPlaceSelector).waitForCount(1);
        await this.application.page.evaluate("document.body.click()");
        await this.application.page.element(menuItemSelector).waitForCount(0);
    }

    async waitForCards(selector: string, count: number): Promise<void> {
        await this.queue.element.element(selector).waitForCount(count);
    }

    /** Pastes what is on the clipboard into the directory on the other file system. */
    async pasteOnOtherFileSystem(): Promise<void> {
        const {page} = this.application;
        const input = this.fileGrid.element.element(pathInputSelector).at(remote);
        await input.click();
        await page.press("Control+a");
        await page.type(otherFileSystem);
        await page.press("Enter");
        await this.pasteOnto(otherFile);
    }

    /** Checks what the open dialog says and closes it. */
    async acceptMessage(text: string): Promise<void> {
        const dialog = confirmDialog(this.application);
        await dialog.waitUntilOpen();
        const message = await dialog.text();
        assert.ok(message.includes(text), message);
        await dialog.press("ok");
    }
}

/** The same, the server moves files but does not copy them. */
class ConnectedToServerWithoutCopies extends ConnectedToServer {
    protected override readonly copiesFiles = false;
}

/** The answer of the server to what it can do stays out until the test lets it through. */
class ConnectedWithoutCapabilities extends ConnectedToServer {
    capabilities!: HeldFutureCalls;

    protected override async beforeConnect(): Promise<void> {
        this.capabilities = await this.application.page.holdFutureBackendCalls(capabilitiesCall);
    }
}

/** The first question what the server can do fails. */
class ConnectedWithFailedCapabilities extends ConnectedToServer {
    protected override async beforeConnect(): Promise<void> {
        await this.application.page.evaluate(`(() => {
            const rpc = globalThis.nui_rpc;
            const backend = rpc.backend;
            rpc.backend = new Proxy(backend, {
                get: (functions, name) => typeof name === "string" && name.endsWith(${JSON.stringify(capabilitiesCall)})
                    ? (responseId) => {
                        rpc.backend = backend;
                        functions[name](responseId, "no such channel");
                    }
                    : functions[name],
            });
        })()`);
    }
}

class ConnectedToFtpServer extends ConnectedToServer {
    override async setup(): Promise<void> {
        const server = await this.startFtpServer({kind: "vsftpd"});
        this.server = server;
        await this.fillServer();
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = {...ftpSession(server), queueOptions: this.queueOptions};
        });
        this.application = await this.startApplication({home});
        const session = await this.application.sessions.beginConnect();
        await answerPasswordPrompt(this.application, server.password);
        await session.waitUntilOpen();
        this.fileGrid = (await session.fileGrid())!;
        await this.fileGrid.waitForRemoteListing();
    }
}

new Suite("Copies and moves within the server").define((suite) => {
    for (const fixtureClass of [ConnectedToServer, ConnectedToServerWithoutCopies]) {
        const server = fixtureClass === ConnectedToServer ? "a server that copies" : "a server that does not copy";

        suite.test(fixtureClass, `cut items pasted into a directory move there on ${server}`, async (fixture) => {
            await fixture.take(directory, "x");
            await fixture.pasteOnto(target);

            await fixture.fileGrid.remoteItem(directory).waitForCount(0);
            assert.equal(await fixture.textOnServer(target, directory, innerFile), innerContent);
            assert.ok(!fs.existsSync(path.join(fixture.localHome, directory)));
            // What was cut is gone from its place, there is nothing to paste any more.
            await fixture.fileGrid.openRemoteMenu(target);
            await fixture.fileGrid.disabledMenuEntry("Paste").waitForCount(1);
        });

        suite.test(fixtureClass, `an existing item is replaced by a move only after a question on ${server}`, async (fixture) => {
            const {application, server} = fixture;
            await server.writeFile(fixture.onServer(target, file), "old\n");
            for (const [answer, expected] of [["no", "old\n"], ["yes", fileContent]] as const) {
                await fixture.take(file, "x");
                await fixture.pasteOnto(target);
                const dialog = confirmDialog(application);
                await dialog.waitUntilOpen();
                assert.ok((await dialog.text()).includes(fixture.onServer(target, file)));
                await dialog.press(answer);
                if (answer === "yes")
                    await fixture.fileGrid.remoteItem(file).waitForCount(0);
                assert.equal(await fixture.textOnServer(target, file), expected);
            }
        });
    }

    suite.test(ConnectedToServer, "a copied directory is pasted with its content", async (fixture) => {
        await fixture.take(directory, "c");
        await fixture.pasteOnto(target);

        await fixture.waitForCards(completedCardSelector, 1);
        assert.equal(await fixture.textOnServer(target, directory, innerFile), innerContent);
        assert.equal(await fixture.textOnServer(directory, innerFile), innerContent);
        assert.deepEqual(await fixture.queue.element.element(routeSelector).texts(), [
            fixture.server.homeDirectory, fixture.onServer(target),
        ]);
    });

    suite.test(ConnectedToServer, "a copy pasted where it comes from gets a free name", async (fixture) => {
        await fixture.take(file, "c");
        await fixture.application.page.press("Control+v");

        await fixture.fileGrid.remoteItem(duplicate).waitForCount(1);
        assert.equal(await fixture.textOnServer(duplicate), fileContent);
        assert.equal(await fixture.textOnServer(file), fileContent);
    });

    suite.test(ConnectedToServer, "a dropped item moves or is copied as the user answers", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.remoteItem(file).click();
        assert.equal(await fileGrid.remoteItem(file).dragOnto(fileGrid.remoteItem(target), ["Control"]), "copy");
        await confirmDialog(application).waitForFocus("no");
        await confirmDialog(application).press("no");
        await fixture.waitForCards(completedCardSelector, 1);
        assert.equal(await fixture.textOnServer(target, file), fileContent);
        assert.equal(await fixture.textOnServer(file), fileContent);

        await fileGrid.remoteItem(directory).click();
        assert.equal(await fileGrid.remoteItem(directory).dragOnto(fileGrid.remoteItem(target)), "move");
        await confirmDialog(application).waitForFocus("yes");
        await confirmDialog(application).press("yes");
        await fileGrid.remoteItem(directory).waitForCount(0);
        assert.equal(await fixture.textOnServer(target, directory, innerFile), innerContent);
    });

    suite.test(ConnectedToServer, "each of several items is replaced only as the user answers", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const names = ["one.txt", "two.txt", "three.txt"];
        const arrivedNames = async (): Promise<string[]> => {
            const texts = await Promise.all(names.map((name) => fixture.textOnServer(target, name)));
            return names.filter((_, index) => texts[index] === "new\n");
        };
        for (const name of names) {
            await server.writeFile(fixture.onServer(name), "new\n");
            await server.writeFile(fixture.onServer(target, name), "old\n");
        }
        await fileGrid.element.element(".nui-file-grid-side").at(remote).click();
        await application.page.press("F5");
        await fileGrid.remoteItem("three.txt").waitForCount(1);
        const dialog = confirmDialog(application);
        const paste = async (...answers: ConfirmButton[]): Promise<void> => {
            await fixture.select(...names);
            await application.page.press("Control+c");
            await fixture.pasteOnto(target);
            for (const answer of answers)
                await dialog.press(answer);
            await dialog.waitUntilClosed();
        };

        await paste("yes", "cancel");
        await paste("none");
        await paste("no", "no", "yes");
        await fixture.waitForCards(completedCardSelector, 1);
        const afterOne = await arrivedNames();
        assert.equal(afterOne.length, 1, afterOne.join(", "));

        await paste("all");
        await fixture.waitForCards(completedCardSelector, 2);
        assert.deepEqual(await arrivedNames(), names);
        for (const name of names)
            assert.equal(await fixture.textOnServer(name), "new\n");
    });

    suite.test(ConnectedToServer, "a file that appears after the question is not replaced and is listed", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const requests = await application.page.holdFutureBackendCalls(addCopyCall);
        await fixture.select(file, directory);
        await application.page.press("Control+x");
        await fixture.pasteOnto(target);
        await requests.waitForHeld(1);
        await server.writeFile(fixture.onServer(target, file), "of somebody else\n");
        await requests.release();

        await fixture.waitForCards(partialSuccessCardSelector, 1);
        assert.equal(await fixture.textOnServer(target, file), "of somebody else\n");
        assert.equal(await fixture.textOnServer(file), fileContent);
        assert.equal(await fixture.textOnServer(target, directory, innerFile), innerContent);
        await fileGrid.remoteItem(directory).waitForCount(0);
        // The directory moved as a whole, the file did not.
        assert.deepEqual(await fixture.queue.element.element(countSelector).texts(), ["1/2"]);
    });

    suite.test(ConnectedToServer, "the card of a move counts what arrived when one of the files is gone", async (fixture) => {
        const {application, fileGrid, server} = fixture;
        const names = ["one.txt", "two.txt", "gone.txt"];
        for (const name of names)
            await server.writeFile(fixture.onServer(name), "content\n");
        await fileGrid.remoteItem(file).click();
        await application.page.press("F5");
        await fileGrid.remoteItem("gone.txt").waitForCount(1);
        const requests = await application.page.holdFutureBackendCalls(addCopyCall);
        await fixture.select(...names);
        await application.page.press("Control+x");
        await fixture.pasteOnto(target);
        await requests.waitForHeld(1);
        await server.run(["rm", fixture.onServer("gone.txt")]);
        await requests.release();

        await fixture.waitForCards(partialSuccessCardSelector, 1);
        assert.deepEqual(await fixture.queue.element.element(countSelector).texts(), ["2/3"]);
    });

    suite.test(ConnectedToServer, "a directory is not pasted into itself", async (fixture) => {
        await fixture.take(directory, "c");
        await fixture.fileGrid.doubleClickRemote(directory);
        await fixture.pasteOnto(innerFile);

        await fixture.acceptMessage(`'${fixture.onServer(directory)}' cannot be copied or moved into itself.`);
        assert.ok(!await fixture.exists(fixture.onServer(directory, directory)));
    });

    suite.test(ConnectedToServer, "a cut directory moves to another file system of the server", async (fixture) => {
        await fixture.take(directory, "x");
        await fixture.pasteOnOtherFileSystem();

        await fixture.fileGrid.remoteItem(directory).waitForCount(1);
        await fixture.waitForCards(completedCardSelector, 1);
        const moved = await fixture.server.readFile(`${otherFileSystem}/${directory}/${innerFile}`);
        assert.equal(moved.toString("utf8"), innerContent);
        assert.ok(!await fixture.exists(fixture.onServer(directory)));
    });

    suite.test(ConnectedToServerWithoutCopies, "a copy cannot be pasted on the server and says why", async (fixture) => {
        const {fileGrid} = fixture;
        await fixture.take(file, "c");

        await fileGrid.openRemoteMenu(target);
        assert.equal(await fileGrid.disabledMenuEntryHint("Paste"), cannotCopy);
        await fixture.closeMenu();
        await fixture.pasteOnto(target);

        await fixture.acceptMessage(cannotCopy);
        assert.ok(!await fixture.exists(fixture.onServer(target, file)));
    });

    suite.test(ConnectedToServerWithoutCopies, "a copy of the server is still pasted on the local side", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fixture.take(file, "c");
        await fileGrid.localItem("..").click();
        await application.page.press("Control+v");
        await confirmDialog(application).press("yes");

        await fileGrid.localItem(file).waitForCount(1);
        assert.equal(fs.readFileSync(path.join(fixture.localHome, file), "utf8"), fileContent);
    });

    suite.test(ConnectedToServerWithoutCopies, "a dropped item only moves", async (fixture) => {
        const {application, fileGrid} = fixture;
        const dialog = confirmDialog(application);
        await fileGrid.remoteItem(file).click();
        const drag = await fileGrid.remoteItem(file).startDrag();
        assert.equal(await drag.over(fileGrid.remoteItem(target), ["Control"]), "move");
        await fileGrid.dropHint(remote, `Move to ${fixture.onServer(target)}`).waitForCount(1);
        await drag.drop();

        // The user asked for a copy, so a move is not what the dialog suggests.
        await dialog.waitForFocus("cancel");
        assert.equal(await dialog.button("no").count(), 0);
        await dialog.press("cancel");
        assert.ok(await fixture.exists(fixture.onServer(file)));

        assert.equal(await fileGrid.remoteItem(file).dragOnto(fileGrid.remoteItem(target)), "move");
        await dialog.waitForFocus("yes");
        await dialog.press("yes");
        await fileGrid.remoteItem(file).waitForCount(0);
        assert.equal(await fixture.textOnServer(target, file), fileContent);
    });

    suite.test(ConnectedToServerWithoutCopies, "a move to another file system fails and says why", async (fixture) => {
        await fixture.take(file, "x");
        await fixture.pasteOnOtherFileSystem();

        await fixture.waitForCards(failedCardSelector, 1);
        await fixture.queue.element.element(errorButtonSelector).click();
        const dialog = confirmDialog(fixture.application);
        await dialog.waitUntilOpen();
        const reasons = (await dialog.text()).split("this server cannot copy files itself");
        assert.equal(reasons.length, 2, `the reason is there once: ${reasons.join("...")}`);
        await dialog.press("ok");
        assert.equal(await fixture.textOnServer(file), fileContent);
        assert.ok(!await fixture.exists(`${otherFileSystem}/${file}`));
    });

    suite.test(ConnectedWithoutCapabilities, "moves and copies wait until the server said what it can do", async (fixture) => {
        const {application, capabilities, fileGrid} = fixture;
        await capabilities.waitForHeld(1);
        await fixture.take(file, "c");
        await fileGrid.openRemoteMenu(target);
        for (const entry of ["Cut", "Paste"])
            assert.ok((await fileGrid.disabledMenuEntryHint(entry))?.startsWith(notSaidYet), entry);
        await fixture.closeMenu();
        await fixture.pasteOnto(target);
        await fixture.acceptMessage(notSaidYet);
        await fixture.take(directory, "x");
        await fixture.acceptMessage(notSaidYet);

        await capabilities.release();
        await fixture.waitUntilItMoves();
        // The refused cut left nothing to paste, not what was copied before.
        await fileGrid.openRemoteMenu(target);
        await fileGrid.disabledMenuEntry("Paste").waitForCount(1);
        await fixture.closeMenu();
        await fixture.take(directory, "x");
        await fixture.pasteOnto(target);
        await fileGrid.remoteItem(directory).waitForCount(0);
        assert.equal(await fixture.textOnServer(target, directory, innerFile), innerContent);
        assert.ok(!await fixture.exists(fixture.onServer(target, file)));
    });

    suite.test(ConnectedWithFailedCapabilities, "a refresh asks a server again that did not say what it can do", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.remoteItem(file).click();
        await application.page.press("F5");
        await fixture.waitUntilItMoves();
        await fixture.take(file, "x");
        await fixture.pasteOnto(target);
        await fileGrid.remoteItem(file).waitForCount(0);
        assert.equal(await fixture.textOnServer(target, file), fileContent);
    });

    suite.test(ConnectedToFtpServer, "an FTP server moves and copies nothing within itself", async (fixture) => {
        const {application, fileGrid} = fixture;
        await fileGrid.openRemoteMenu(file);
        const labels = await fileGrid.menuLabels();
        assert.ok(labels.includes("Rename"), labels.join(", "));
        assert.deepEqual(["Cut", "Copy", "Paste"].filter((entry) => labels.includes(entry)), []);
        await fixture.closeMenu();

        const drag = await fileGrid.remoteItem(file).startDrag();
        assert.equal(await drag.over(fileGrid.remoteItem(target)), "none");
        await fileGrid.dropHint(remote).waitForCount(0);
        await drag.drop();
        for (const key of ["c", "x"] as const) {
            await fixture.take(file, key);
            await fixture.pasteOnto(target);
        }
        // Whatever the drop or a paste started would be done before the directory is listed.
        await fileGrid.doubleClickRemote(target);
        await fileGrid.remoteItem(directory).waitForCount(0);
        assert.equal(await confirmDialog(application).question(), null);
        assert.equal(await fixture.textOnServer(file), fileContent);
        assert.ok(!await fixture.exists(fixture.onServer(target, file)));
    });
});
