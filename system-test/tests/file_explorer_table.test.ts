import assert from "node:assert/strict";
import {Fixture, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {FileGrid} from "../framework/index.ts";

const sessionName = "test server";
const nameColumn = 0;
const sizeColumn = 1;
/** Widths are whole pixels and rounded, the mouse stops at whole pixels. */
const widthTolerance = 2;

/** An application connected to an SSH server, whose file explorer shows the local side as a table. */
class LocalTable extends Fixture {
    fileGrid!: FileGrid;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = sshSession(home, server);
        });
        await trustHostKeys(home, server);
        const application = await this.startApplication({home});
        const fileGrid = await (await application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
        await this.fileGrid.showLocalView("Table");
    }
}

function assertWidths(actual: number[], expected: number[]): void {
    const near = actual.length === expected.length && actual.every((width, index) => Math.abs(width - expected[index]) <= widthTolerance);
    assert.ok(near, `the columns are ${expected.join(", ")} px wide: ${actual.join(", ")}`);
}

// What the frontend throws fails these tests as well, the fixture checks that.
new Suite("File explorer table").define((suite) => {
    suite.test(LocalTable, "a dragged column is as wide as it was dragged", async ({fileGrid}) => {
        const before = await fileGrid.localTableWidths();

        await fileGrid.dragLocalTableColumn(nameColumn, -40);

        const [name, ...others] = before.columns;
        assertWidths((await fileGrid.localTableWidths()).columns, [name - 40, ...others]);
    });

    suite.test(LocalTable, "dragged columns follow the width of the table", async ({fileGrid}) => {
        await fileGrid.dragLocalTableColumn(sizeColumn, 30);
        const before = await fileGrid.localTableWidths();

        await fileGrid.dragSideHandle(150);

        const after = await fileGrid.localTableWidths();
        assert.ok(after.table > before.table + 100, `the table grew from ${before.table} px to ${after.table} px`);
        assertWidths(after.columns, before.columns.map((width) => (width * after.table) / before.table));
    });

    suite.test(LocalTable, "dragged columns get their widths back when the table was narrow for a while", async ({fileGrid}) => {
        await fileGrid.dragLocalTableColumn(sizeColumn, 30);
        const before = await fileGrid.localTableWidths();

        await fileGrid.dragSideHandle(-380);
        const narrow = await fileGrid.localTableWidths();
        await fileGrid.dragSideHandle(380);

        const shares = before.columns.map((width) => (width * narrow.table) / before.table);
        const stopped = narrow.columns.some((width, index) => width > shares[index] + widthTolerance);
        assert.ok(stopped, `a column stopped getting narrower with the table: ${narrow.columns.join(", ")}`);
        assertWidths((await fileGrid.localTableWidths()).columns, before.columns);
    });

    suite.test(LocalTable, "dragged columns follow a width that changed while the icons were shown", async ({fileGrid}) => {
        await fileGrid.dragLocalTableColumn(sizeColumn, 30);
        const before = await fileGrid.localTableWidths();

        await fileGrid.showLocalView("Icons");
        await fileGrid.dragSideHandle(150);
        await fileGrid.showLocalView("Table");

        const after = await fileGrid.localTableWidths();
        assert.ok(after.table > before.table + 100, `the table grew from ${before.table} px to ${after.table} px`);
        assertWidths(after.columns, before.columns.map((width) => (width * after.table) / before.table));
    });
});
