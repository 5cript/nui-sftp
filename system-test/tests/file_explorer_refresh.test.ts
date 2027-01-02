import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Configuration, FileGrid, Page, PageElement} from "../framework/index.ts";

const files = ["b.txt", "c.txt", "d.txt"];
const local = 0;
const pageSize = 12;
const manyFiles = Array.from({length: 300}, (_, index) => `many-${String(index).padStart(3, "0")}.txt`);
/** What the backend calls a regular file in a listing. */
const regularFileType = 1;
const refreshKey = "F5";
const itemSelector = "[data-index]";
const filterSelector = ".nui-file-grid-filter input";
/** The name of an item in the icons, the tiles and the table. */
const nameSelector = [
    ".nui-file-grid-item-icons > div",
    ".nui-file-grid-tile-name",
    ".nui-file-grid-table-row > :first-child span",
].join(", ");

/** An application with a local shell open, whose file explorer lists a home with some files. */
class ListedFiles extends Fixture {
    page!: Page;
    fileGrid!: FileGrid;
    home!: string;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["workstation"] = shellSession();
            this.configure(configuration);
        });
        this.home = home.directory;
        for (const name of this.initialFiles())
            this.write(name, "text\n");
        const application = await this.startApplication({home});
        this.page = application.page;
        const fileGrid = await (await application.connect()).fileGrid();
        assert.ok(fileGrid !== null);
        this.fileGrid = fileGrid;
        await this.fileGrid.localItem(files[0]).waitForCount(1);
    }

    protected configure(_configuration: Configuration): void {}

    protected initialFiles(): string[] {
        return files;
    }

    write(name: string, content: string): void {
        fs.writeFileSync(path.join(this.home, name), content);
    }

    /** Refreshes the local side, which has the focus after a click on one of its items. */
    async refresh(): Promise<void> {
        await this.click("b.txt");
        await this.page.press(refreshKey);
    }

    /** Clicks an item in any view. Its name does not take the mouse, the item around it does. */
    async click(name: string): Promise<void> {
        await this.item(name).waitForCount(1);
        await (await this.itemAround(name)).click();
    }

    /** Clicks an item with a key held: "Control", "Shift". */
    async clickHolding(key: string, name: string): Promise<void> {
        const {x, y} = await (await this.itemAround(name)).actionPoint("click");
        await this.page.clickAt(x, y, "left", [key]);
    }

    /** Hides the files that do not match the text. */
    async filter(text: string): Promise<void> {
        await this.fileGrid.element.element(filterSelector).at(0).click();
        await this.page.insertText(text);
        await this.page.press("Enter");
    }

    private async itemAround(name: string): Promise<PageElement> {
        const index = await this.page.evaluate<string>(`${this.item(name).lookup()}.closest("${itemSelector}").dataset.index`);
        return this.fileGrid.element.element(`[data-index="${index}"]`).at(0);
    }

    /** The name of an item in any view: in the table and the tiles the item has more text than that. */
    item(name: string): PageElement {
        return this.fileGrid.element.element(nameSelector, name);
    }

    /** Marks the elements of the files shown now, a new element for a file has no mark. */
    async mark(): Promise<void> {
        for (const name of files)
            await this.page.evaluate(`${this.item(name).lookup()}.closest("${itemSelector}").marked = true`);
    }

    /** The files whose element in the listing fulfills a JavaScript condition on `item`. */
    private async filesWhere(condition: string): Promise<string[]> {
        const answers = await Promise.all(
            files.map((name) =>
                this.page.evaluate<boolean>(`((item) => ${condition})(${this.item(name).lookup()}.closest("${itemSelector}"))`),
            ),
        );
        return files.filter((_, index) => answers[index]);
    }

    /** The positions the items of the listing say they have, in the order they are shown. */
    shownPositions(): Promise<number[]> {
        return this.page.evaluate<number[]>(
            `[...${this.fileGrid.element.element(".nui-file-grid-side").at(local).lookup()}.querySelectorAll("${itemSelector}")]
                .map((item) => Number(item.dataset.index))`,
        );
    }

    async assertPositionsMatchTheOrder(): Promise<void> {
        const positions = await this.shownPositions();
        assert.ok(positions.length > 0);
        assert.deepEqual(positions, positions.map((_, index) => index));
    }

    markedFiles(): Promise<string[]> {
        return this.filesWhere("item.marked === true");
    }

    selectedFiles(): Promise<string[]> {
        return this.filesWhere('item.classList.contains("selected")');
    }
}

/** The same with a listing that is a lot longer than its view. */
class ManyListedFiles extends ListedFiles {
    protected override initialFiles(): string[] {
        return [...files, ...manyFiles];
    }

    override write(name: string, content: string): void {
        // Different sizes, in another order than the names.
        const number = manyFiles.indexOf(name);
        super.write(name, number < 0 ? content : "x".repeat((number * 7919) % 4001));
    }
}

/** The same with pages that hold only a few items more than there are. */
class ListedFilesInPages extends ListedFiles {
    protected override configure(configuration: Configuration): void {
        configuration.uiOptions.fileGridPageSize = pageSize;
    }
}

new Suite("File explorer refresh").define((suite) => {
    suite.test(ListedFiles, "a refresh keeps the elements of files that did not change", async (fixture) => {
        await fixture.fileGrid.chooseView(local, "Table");
        await fixture.mark();
        fixture.write("a.txt", "new\n");
        fixture.write("c.txt", "text that is a lot longer than before\n");

        await fixture.refresh();

        await fixture.item("a.txt").waitForCount(1);
        assert.deepEqual(await fixture.markedFiles(), ["b.txt", "d.txt"]);
    });

    suite.test(ListedFiles, "a file that is gone leaves the listing with a refresh", async (fixture) => {
        fs.rmSync(path.join(fixture.home, "c.txt"));

        await fixture.refresh();

        await fixture.item("c.txt").waitForCount(0);
        assert.equal(await fixture.item("b.txt").count(), 1);
        assert.equal(await fixture.item("d.txt").count(), 1);
    });

    suite.test(ListedFiles, "the selection stays on its files when a refresh adds one before them", async (fixture) => {
        await fixture.fileGrid.localItem("b.txt").click();
        await fixture.page.press("Shift+ArrowRight");
        assert.deepEqual(await fixture.selectedFiles(), ["b.txt", "c.txt"]);
        fixture.write("a.txt", "new\n");

        await fixture.page.press(refreshKey);

        await fixture.fileGrid.localItem("a.txt").waitForCount(1);
        assert.deepEqual(await fixture.selectedFiles(), ["b.txt", "c.txt"]);
    });

    suite.test(ListedFiles, "another order keeps the elements and the selection", async (fixture) => {
        await fixture.fileGrid.chooseView(local, "Tiles");
        await fixture.click("b.txt");
        await fixture.mark();

        await fixture.fileGrid.chooseOrder(local, "Name Descending");

        const names = await fixture.fileGrid.tileNames(local);
        assert.ok(names.indexOf("d.txt") < names.indexOf("b.txt"), names.join(", "));
        assert.deepEqual(await fixture.markedFiles(), files);
        assert.deepEqual(await fixture.selectedFiles(), ["b.txt"]);
    });

    suite.test(ListedFiles, "a click with Control held adds to the selection made in another order", async (fixture) => {
        await fixture.click("b.txt");
        await fixture.fileGrid.chooseOrder(local, "Name Descending");

        await fixture.clickHolding("Control", "c.txt");

        assert.deepEqual(await fixture.selectedFiles(), ["b.txt", "c.txt"]);
    });

    suite.test(ListedFiles, "a click with Shift held selects from the file clicked in another order", async (fixture) => {
        await fixture.click("b.txt");
        await fixture.fileGrid.chooseOrder(local, "Name Descending");

        await fixture.clickHolding("Shift", "d.txt");

        assert.deepEqual(await fixture.selectedFiles(), ["b.txt", "c.txt", "d.txt"]);
    });

    suite.test(ListedFiles, "a filter keeps showing its matches in another order", async (fixture) => {
        await fixture.filter("b");
        await fixture.item("d.txt").waitForCount(0);

        await fixture.fileGrid.chooseOrder(local, "Name Descending");

        await fixture.item("b.txt").waitForCount(1);
        assert.equal(await fixture.item("d.txt").count(), 0);
    });

    suite.test(ListedFiles, "the items know their positions after a refresh and in another order", async (fixture) => {
        await fixture.assertPositionsMatchTheOrder();
        fixture.write("a.txt", "new\n");
        fs.rmSync(path.join(fixture.home, "c.txt"));

        await fixture.refresh();
        await fixture.item("a.txt").waitForCount(1);
        await fixture.assertPositionsMatchTheOrder();

        await fixture.fileGrid.chooseOrder(local, "Name Descending");
        await fixture.assertPositionsMatchTheOrder();
    });

    suite.test(ListedFiles, "a name that is listed twice is selected once after a refresh", async (fixture) => {
        await fixture.click("b.txt");
        const listings = await fixture.page.holdBackendCalls("RpcFilesystem::listFiles");
        await fixture.page.press(refreshKey);
        await listings.waitForHeld(1);

        await listings.answer(0, {
            success: true,
            files: ["b.txt", "b.txt", "c.txt"].map((name) => ({name, type: regularFileType})),
        });

        await fixture.item("b.txt").waitForCount(2);
        assert.equal(await fixture.fileGrid.element.element(`${itemSelector}.selected`).count(), 1);
        await listings.release();
    });

    suite.test(ListedFilesInPages, "a refresh shows the first page once the items no longer fit, and all when they do again", async (fixture) => {
        const before = await fixture.shownPositions();
        assert.ok(before.length < pageSize, `${before.length} items are shown`);
        const added = Array.from({length: pageSize}, (_, index) => `e-${index}.txt`);
        for (const name of added)
            fixture.write(name, "new\n");

        await fixture.refresh();
        await fixture.item("e-0.txt").waitForCount(1);
        assert.equal((await fixture.shownPositions()).length, pageSize);
        await fixture.assertPositionsMatchTheOrder();

        for (const name of added)
            fs.rmSync(path.join(fixture.home, name));
        await fixture.refresh();
        await fixture.item("e-0.txt").waitForCount(0);
        assert.deepEqual(await fixture.shownPositions(), before);
    });

    suite.test(ManyListedFiles, "another order leaves the listing scrolled to where it was", async (fixture) => {
        await fixture.fileGrid.scrollTo(local, 600);
        await fixture.page.nextFrames();
        const before = await fixture.fileGrid.scrollPosition(local);
        assert.ok(before > 0);

        await fixture.fileGrid.chooseOrder(local, "Size Ascending");

        await fixture.page.nextFrames();
        assert.equal(await fixture.fileGrid.scrollPosition(local), before);
    });
});
