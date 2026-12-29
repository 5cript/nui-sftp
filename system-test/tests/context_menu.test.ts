import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {Fixture, shellSession, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {FileGrid, Page} from "../framework/index.ts";

const fileName = "notes.txt";
const directoryName = "photos";
/** Only on the server, so a mix-up of the sides shows. */
const remoteDirectoryName = "backup";
const synchronize = "Synchronize...";
const synchronizeHint = "Select exactly one directory on each side to synchronize.";
const addToFavorites = "Add to Favorites";
const properties = "Properties";
const propertiesDialogSelector = ".file-property-dialog-content";
const menuSelector = ".script-nui-popup-menu:not(.script-nui-popup-menu--measuring)";
const menuEntrySelector = `${menuSelector} .script-nui-popup-menu__item`;
const viewMenuButtonSelector = "[id^=nfe-view-]";
/** The context menu of a side does not fit into the first, the shorter menus of its buttons not into the second. */
const lowPage = 420;
const veryLowPage = 160;
const pageWidth = 1600;
/** More than any menu is high. */
const scrolledPixels = 2_000;
const local = 0;

const localEntries = [
    "Cut",
    "Copy",
    "Paste",
    "Rename",
    "Delete",
    "Open in Editor",
    "Open",
    "Open With",
    "Open in File Manager",
    "Properties",
];
const uploadEntries = ["Upload", "Upload as Archive", "Upload and Watch", "Synchronize..."];
const remoteEntries = [
    "Cut",
    "Copy",
    "Paste",
    "Rename",
    "Delete",
    "Download",
    "Download as Archive",
    "Open in Editor",
    "Open",
    "Open With",
    "Open Externally and Watch",
    "Open Externally With and Watch",
    "Properties",
    "Synchronize...",
];

/** Checks that the open context menu lists each of the entries, wherever it lists them. */
async function assertMenuLists(fileGrid: FileGrid, entries: string[]): Promise<void> {
    const labels = await fileGrid.menuLabels();
    for (const entry of entries)
        assert.ok(labels.includes(entry), `the menu lists ${entry}: ${labels.join(", ")}`);
}

/** An application connected to an SSH server, both sides of its file explorer list a home with the file and the directory. */
class ConnectedToServer extends Fixture {
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        await server.writeFile(`${server.homeDirectory}/${fileName}`, "text\n");
        await server.run(["mkdir", `${server.homeDirectory}/${directoryName}`, `${server.homeDirectory}/${remoteDirectoryName}`]);
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions["test server"] = sshSession(home, server);
        });
        fs.writeFileSync(path.join(home.directory, fileName), "text\n");
        fs.mkdirSync(path.join(home.directory, directoryName));
        await trustHostKeys(home, server);
        const application = await this.startApplication({home});
        const fileGrid = await (await application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
        await this.fileGrid.waitForRemoteListing();
    }
}

interface Box {
    top: number;
    bottom: number;
    left: number;
}

class ConnectedInLowWindow extends ConnectedToServer {
    get page(): Page {
        return this.fileGrid.session.owner.page;
    }

    /** Where the only shown element with this selector, and with this text in it, is. */
    async boxOf(selector: string, text = ""): Promise<Box> {
        await this.page.element(selector, text === "" ? undefined : text).waitForCount(1);
        return this.page.evaluate<Box>(`(() => {
            const {top, bottom, left} = [...document.querySelectorAll(${JSON.stringify(selector)})]
                .find((element) => element.textContent.includes(${JSON.stringify(text)})).getBoundingClientRect();
            return {top, bottom, left};
        })()`);
    }

    /** Checks that the open menu is within a page of that height, and turns the mouse wheel over it until its end. */
    async scrollMenuToEnd(pageHeight: number): Promise<void> {
        const {top, bottom, left} = await this.boxOf(menuSelector);
        assert.ok(top >= 0 && bottom <= pageHeight, `the menu goes from ${top} to ${bottom}`);
        await this.page.turnWheelAt(left + 20, top + 20, scrolledPixels);
        await this.page.waitFor(
            `(({scrollTop, scrollHeight, clientHeight}) => scrollTop > 0 && scrollTop + clientHeight >= scrollHeight - 1 || null)(
                document.querySelector(${JSON.stringify(menuSelector)}))`,
            "the menu to be at its end",
        );
    }
}

/** An application with a local shell open, whose file explorer has only the local side. */
class OpenLocalShell extends Fixture {
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["workstation"] = shellSession();
        });
        fs.writeFileSync(path.join(home.directory, fileName), "text\n");
        const application = await this.startApplication({home});
        const fileGrid = await (await application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
    }
}

/** Waits for the sync dialog that compares the local directory with the one on the server, named in this order. */
async function waitForSyncDialog(fileGrid: FileGrid): Promise<void> {
    await fileGrid.session.owner.page.waitFor(
        `__systemTest.resolveAll({css: ".sync-dialog-title"}).map(__systemTest.textOf)
            .some((title) => /${directoryName}.*${remoteDirectoryName}/.test(title))`,
        "the sync dialog to name both directories",
    );
}

new Suite("Context menu of the file explorer").define((suite) => {
    suite.test(ConnectedToServer, "Synchronize on the local side takes the directory selected on each side", async ({fileGrid}) => {
        await fileGrid.remoteItem(remoteDirectoryName).click();
        await fileGrid.openLocalMenu(directoryName);
        await fileGrid.chooseMenuEntry(synchronize);
        await waitForSyncDialog(fileGrid);
    });

    suite.test(ConnectedToServer, "Synchronize on the remote side takes the directory selected on each side", async ({fileGrid}) => {
        await fileGrid.localItem(directoryName).click();
        await fileGrid.openRemoteMenu(remoteDirectoryName);
        await fileGrid.chooseMenuEntry(synchronize);
        await waitForSyncDialog(fileGrid);
    });

    suite.test(ConnectedToServer, "Synchronize is disabled and says why without a directory selected on each side", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(directoryName);
        assert.equal(await fileGrid.disabledMenuEntryHint(synchronize), synchronizeHint);
    });

    suite.test(ConnectedToServer, "a local item has its entries and those for the server", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(fileName);
        await assertMenuLists(fileGrid, [...localEntries, ...uploadEntries]);
    });

    suite.test(ConnectedToServer, "a remote item has its entries", async ({fileGrid}) => {
        await fileGrid.openRemoteMenu(fileName);
        await assertMenuLists(fileGrid, remoteEntries);
    });

    suite.test(ConnectedToServer, "a local directory can also be added to the favorites", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(directoryName);
        await assertMenuLists(fileGrid, [...localEntries, ...uploadEntries, addToFavorites]);
    });

    suite.test(ConnectedToServer, "a remote directory can also be added to the favorites", async ({fileGrid}) => {
        await fileGrid.openRemoteMenu(directoryName);
        await assertMenuLists(fileGrid, [...remoteEntries, addToFavorites]);
    });

    suite.test(ConnectedInLowWindow, "a menu that is taller than the window scrolls to all of its entries", async (fixture) => {
        await fixture.page.resize(pageWidth, lowPage);
        await fixture.fileGrid.openLocalMenu(directoryName);
        assert.ok((await fixture.boxOf(menuEntrySelector, properties)).top > lowPage);

        await fixture.scrollMenuToEnd(lowPage);
        assert.ok((await fixture.boxOf(menuEntrySelector, properties)).bottom <= lowPage);
        await fixture.fileGrid.chooseMenuEntry(properties);
        await fixture.page.element(propertiesDialogSelector).waitForCount(1);
    });

    suite.test(ConnectedInLowWindow, "a menu of a button that is taller than the window scrolls", async (fixture) => {
        await fixture.page.resize(pageWidth, veryLowPage);
        await fixture.fileGrid.element.element(viewMenuButtonSelector).at(local).click();
        await fixture.scrollMenuToEnd(veryLowPage);
    });

    suite.test(OpenLocalShell, "a local item in a local shell session has its entries", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(fileName);
        await assertMenuLists(fileGrid, localEntries);
        const labels = await fileGrid.menuLabels();
        assert.deepEqual(uploadEntries.filter((entry) => labels.includes(entry)), []);
    });
});
