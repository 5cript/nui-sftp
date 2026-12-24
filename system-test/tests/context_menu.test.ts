import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {Fixture, shellSession, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {FileGrid} from "../framework/index.ts";

const fileName = "notes.txt";
const directoryName = "photos";
/** Only on the server, so a mix-up of the sides shows. */
const remoteDirectoryName = "backup";
const synchronize = "Synchronize...";
const synchronizeHint = "Select exactly one directory on each side to synchronize.";
const addToFavorites = "Add to Favorites";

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

    suite.test(OpenLocalShell, "a local item in a local shell session has its entries", async ({fileGrid}) => {
        await fileGrid.openLocalMenu(fileName);
        await assertMenuLists(fileGrid, localEntries);
        const labels = await fileGrid.menuLabels();
        assert.deepEqual(uploadEntries.filter((entry) => labels.includes(entry)), []);
    });
});
