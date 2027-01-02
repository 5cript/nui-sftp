// The panels of a session. A session has those its layout contains, the accessors of Session resolve null for the
// others. So far they say little more than that the panel is there, they are the places for what tests need next.
import path from "node:path";
import {byAttribute, byTestId} from "../page.ts";
import type {PageElement, WaitOptions} from "../page.ts";
import {documentEditor} from "./editor.ts";
import type {DocumentEditor} from "./editor.ts";
import type {Session} from "./sessions.ts";

const transferTargetId = "transfer-target";
const dropHintId = "drop-hint";
const transferLimitId = "transfer-limit";
const transferLimitButtonId = "transfer-limit-button";
const transferLimitSwitchId = "transfer-limit-switch";
const enabledAttribute = "data-test-enabled";
/** On the file explorer once its remote side shows a listing, the first one arrives a moment after the session opened. */
const remoteListedAttribute = "data-test-remote-listed";
/** The file explorer component renders the local side first, its items carry their index. */
const sideSelector = ".nui-file-grid-side";
const favoriteSelector = ".nui-file-grid-places-item-label";
const viewMenuButtonSelector = "[id^=nfe-view-]";
const sortMenuButtonSelector = "[id^=nfe-sort-]";
const placesSelector = ".nui-file-grid-places";
/** Shows and hides Places, the first button of the toolbar. */
const placesButtonSelector = ".nui-file-grid-head-tools > button";
const columnGrabberSelector = ".nui-file-grid-grabber";
const tilesSelector = ".nui-file-grid-tiles";
const iconsSelector = ".nui-file-grid-icons";
const otherColumnButtonSelector = ".nui-file-grid-head-end button";
const itemSelector = "[data-index]";
const tileNameSelector = ".nui-file-grid-tile-name";
const remoteOriginSelector = ".nui-file-grid-origin-remote";
const originChipSelector = ".nui-file-grid-path-bar .nui-file-grid-origin-chip";
const tableSelector = ".nui-file-grid-table";
const tableHeaderCellSelector = ".nui-file-grid-table-header-cell";
/** The handle between the sides, dragging it makes one wider and the other narrower. */
const sideHandleSelector = ".nui-file-grid-grabber";
const dropdownMenuSelector = ".script-nui-dropdown-menu";
const viewMenuLabel = "View";
const originMenuItemSelector = ".nui-file-grid-path-bar .nui-file-grid-origin-menu-item";
const originReasonSelector = ".nui-file-grid-origin-menu-item-reason";
const originMenuLabelSelector = `${originMenuItemSelector}[role=menuitemradio] .nui-file-grid-origin-menu-item-label`;
const originLabels = {local: "Local", remote: "Remote"};
const swapEntrySelector = ".nui-file-grid-origin-menu-swap";
/** What a side shows in place of its items until the user presses its button. */
const noticeButtonSelector = ".nui-file-grid-notice button";
const retryLabel = "Retry";
const hiddenStyle = /display:\s*none/;
/** The file explorer component puts the id of a side behind this in the id of the side's New menu. */
const sideIdPrefix = "nfe-new-";
/** The popup menu component renders the entries of a context menu with this class. */
const menuItemSelector = ".script-nui-popup-menu__item";
/** The menu is measured for a frame before it is in its place, a click then does not close it. */
const menuInPlaceSelector = ".script-nui-popup-menu:not(.script-nui-popup-menu--measuring)";
const disabledMenuItemSelector = ".script-nui-popup-menu__item--disabled";
const openInEditorLabel = "Open in Editor";
/** SharedData::FileType::Regular. */
const regularFileType = 1;
/** Lumino renders the label of a dock tab with this class; documents open in front of the file explorer's tab. */
const dockTabLabelSelector = ".lm-TabBar-tabLabel";
const fileExplorerTabLabel = "File Explorer";
const fileTrackingTabLabel = "File Tracking";
/** Lumino marks the widget of a dock tab with this role and names the tab's element in the attribute. */
const dockWidgetSelector = "[role=tabpanel]";
const dockTabIdAttribute = "aria-labelledby";

export class SessionComponent {
    readonly session: Session;
    /** The root element of the panel, for what the component does not cover yet. */
    readonly element: PageElement;

    constructor(session: Session, element: PageElement) {
        this.session = session;
        this.element = element;
    }

    /**
     * The dock tab of the panel, found by its id and not by its label: a terminal's tab is renamed after its process.
     * It stays the same tab for as long as it is open, so take it before the panel closes.
     */
    async tab(options: WaitOptions = {}): Promise<PageElement> {
        const page = this.session.owner.page;
        const id = await page.waitFor<string>(
            `${this.element.lookup()}?.closest("${dockWidgetSelector}")?.getAttribute("${dockTabIdAttribute}")`,
            `the dock tab of ${this.element}`,
            options,
        );
        return page.element(byAttribute("id", id));
    }
}

/** One terminal of a session: of the SSH connection, or of a local shell. */
export class Terminal extends SessionComponent {
    /** Names the channel of the terminal towards the backend, unique in the application. */
    readonly channelId: string;

    constructor(session: Session, element: PageElement, channelId: string) {
        super(session, element);
        this.channelId = channelId;
    }
}

/** Where a side of the file explorer shows its files from. */
export type Origin = "local" | "remote";

/** How a side of the file explorer shows its items, by the entries of its View menu. */
export type View = "Icons" | "Tiles" | "Table";

/** The widths of the table view of a side, in pixels. */
export interface TableWidths {
    table: number;
    columns: number[];
}

/** The file explorer with its local and, for a server, its remote side. */
export class FileGrid extends SessionComponent {
    /** Waits until the remote side shows a listing: its first one, of the home directory, unless a test went on. */
    waitForRemoteListing(options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(remoteListedAttribute, true, options);
    }

    /** An item of the local side's listing by its name. */
    localItem(name: string): PageElement {
        return this.element.element(sideSelector).at(0).element(itemSelector, name);
    }

    /** The second local side, which a local session makes when it first shows two columns. */
    secondLocalItem(name: string): PageElement {
        return this.element.element(sideSelector).at(1).element(itemSelector, name);
    }

    /** An item in the listing of a side, sides in the order they were made: a server's side before a second local one. */
    item(side: number, name: string): PageElement {
        return this.element.element(sideSelector).at(side).element(itemSelector, name);
    }

    /** The name of an item in the tiles view of a side, sides in the order they were made. */
    tileName(side: number, name: string): PageElement {
        return this.element.element(sideSelector).at(side).element(tileNameSelector, name);
    }

    /** The button of a side that hides the other column or shows it again, sides in the order they were made. */
    otherColumnButton(side: number): PageElement {
        return this.element.element(sideSelector).at(side).element(otherColumnButtonSelector);
    }

    /** The button a side shows in place of its items while the file system of the server is not open. */
    openChannelButton(side: number): PageElement {
        return this.element.element(sideSelector).at(side).element(noticeButtonSelector);
    }

    /** The same button once opening the file system failed. */
    openChannelFailure(side: number): PageElement {
        return this.element.element(sideSelector).at(side).element(noticeButtonSelector, retryLabel);
    }

    /** A favorite in the Places of a side, sides in the order they were made. */
    favorite(side: number, name: string): PageElement {
        return this.element.element(sideSelector).at(side).element(favoriteSelector, name);
    }

    /** The tiles view of a side, there while the side shows it. */
    tilesView(side: number): PageElement {
        return this.element.element(sideSelector).at(side).element(tilesSelector);
    }

    /** Picks a view by its label in the View menu of a side: "Icons", "Tiles", "Table". */
    async chooseView(side: number, label: string, options: WaitOptions = {}): Promise<void> {
        await this.element.element(sideSelector).at(side).element(viewMenuButtonSelector).click(options);
        await this.chooseMenuEntry(label, options);
    }

    /** Picks an order by its label in the Sort menu of a side. */
    async chooseOrder(side: number, label: string, options: WaitOptions = {}): Promise<void> {
        await this.element.element(sideSelector).at(side).element(sortMenuButtonSelector).click(options);
        await this.chooseMenuEntry(label, options);
    }

    /** The names of the items a side lists in its tiles view, in the order it shows them. */
    tileNames(side: number): Promise<string[]> {
        return this.element.element(sideSelector).at(side).element(tileNameSelector).texts();
    }

    /** Shows the Places of a side, or hides them. */
    async togglePlaces(side: number, options: WaitOptions = {}): Promise<void> {
        await this.element.element(sideSelector).at(side).element(placesButtonSelector).at(0).click(options);
    }

    async showsPlaces(side: number): Promise<boolean> {
        const [style] = await this.element.element(sideSelector).at(side).element(placesSelector).attributes("style");
        return !hiddenStyle.test(style ?? "");
    }

    /** The width of each side in pixels, in the order the sides were made. */
    widths(): Promise<number[]> {
        return this.session.owner.page.evaluate<number[]>(
            `[...document.querySelectorAll(${JSON.stringify(sideSelector)})]
                .filter((side) => side.closest('${byTestId("session", {"session-id": this.session.id})}') !== null)
                .map((side) => Math.round(side.getBoundingClientRect().width))`,
        );
    }

    /** Drags the divider between the columns by that many pixels to the right. */
    async moveDivider(pixels: number, options: WaitOptions = {}): Promise<void> {
        const {page} = this.session.owner;
        const {x, y} = await this.element.element(columnGrabberSelector).actionPoint("drag", options);
        await page.drag(x, y, x + pixels, y);
    }

    /** How far a side in the icons view is scrolled down, in pixels. */
    scrollPosition(side: number): Promise<number> {
        return this.session.owner.page.evaluate<number>(`${this.iconsExpression(side)}.scrollTop`);
    }

    /** Scrolls a side in the icons view. */
    async scrollTo(side: number, position: number): Promise<void> {
        await this.session.owner.page.evaluate(`void (${this.iconsExpression(side)}.scrollTop = ${position})`);
    }

    /** Which sides the columns show, in the order the sides were made: a hidden one is false. */
    async shownSides(): Promise<boolean[]> {
        const styles = await this.element.element(sideSelector).attributes("style");
        return styles.map((style) => !hiddenStyle.test(style ?? ""));
    }

    /** Whether a side is dimmed and takes no input, sides in the order they were made. */
    isBlocked(side: number): Promise<boolean> {
        return this.element.element(sideSelector).at(side).hasAttribute("inert");
    }

    /** Waits until a side is blocked, or no longer. */
    waitForBlocked(side: number, expected: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.element(sideSelector).at(side).waitForAttribute("inert", expected, options);
    }

    /** Opens the context menu of a local item, after bringing the file explorer's tab to the front. */
    async openLocalMenu(name: string, options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileExplorerTabLabel).click(options);
        const item = this.localItem(name);
        await item.click(options);
        await item.rightClick(options);
    }

    /**
     * Double clicks a local item, after bringing the file explorer's tab to the front. A small text file opens in the
     * editor, as documentEditor(directory/name) shows, other files open externally.
     */
    async doubleClickLocal(name: string, options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileExplorerTabLabel).click(options);
        await this.localItem(name).doubleClick(options);
    }

    /** An item of the remote side's listing by its name. */
    remoteItem(name: string): PageElement {
        return this.element.element(sideSelector).at(1).element(itemSelector, name);
    }

    /** Double clicks a remote item, after bringing the file explorer's tab to the front. */
    async doubleClickRemote(name: string, options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileExplorerTabLabel).click(options);
        await this.remoteItem(name).doubleClick(options);
    }

    /** Opens the context menu of a remote item, after bringing the file explorer's tab to the front. */
    async openRemoteMenu(name: string, options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileExplorerTabLabel).click(options);
        const item = this.remoteItem(name);
        await item.click(options);
        await item.rightClick(options);
    }

    /** Clicks outside of the open menu, which closes it. */
    async closeMenu(): Promise<void> {
        const {page} = this.session.owner;
        await page.element(menuInPlaceSelector).waitForCount(1);
        await page.evaluate("document.body.click()");
        await page.element(menuItemSelector).waitForCount(0);
    }

    /** The labels of the context menu that is open. */
    menuLabels(): Promise<string[]> {
        return this.session.owner.page.element(menuItemSelector).texts();
    }

    /** An entry of the open context menu, if it is disabled. */
    disabledMenuEntry(label: string): PageElement {
        return this.session.owner.page.element(disabledMenuItemSelector, label);
    }

    /** What the disabled entry of the open context menu says as its hint. */
    async disabledMenuEntryHint(label: string, options: WaitOptions = {}): Promise<string | null> {
        return this.session.owner.page.element(disabledMenuItemSelector, label).attribute("title", options);
    }

    /**
     * Tells the application that a file was dropped from the desktop on a side, as the backend does on Windows, macOS
     * and with CEF. The drop is a copy into the directory the side shows.
     *
     * @param side Its origin in a session with a server, its place in the order the sides were made in a local one.
     */
    async dropFromDesktop(side: Origin | number, file: string): Promise<void> {
        const menuId = await this.element
            .element(sideSelector)
            .at(typeof side === "number" ? side : ["local", "remote"].indexOf(side))
            .element(`[id^="${sideIdPrefix}"]`)
            .attribute("id");
        const message = {
            sideId: menuId!.slice(sideIdPrefix.length),
            copy: true,
            entries: [{path: file, entry: {name: path.basename(file), type: regularFileType}}],
        };
        await this.session.owner.page.evaluate(
            `void globalThis.nui_rpc.frontend["SessionArea::onFilesDropped"](${JSON.stringify(message)})`,
        );
    }

    /** The label on a side while a drop would go to it, there only then. Sides in the order they were made. */
    dropHint(side: number, text?: string): PageElement {
        return this.element.element(sideSelector).at(side).element(byTestId(dropHintId), text);
    }

    /** The hint of an entry of the open context menu, disabled or not. */
    async menuEntryHint(label: string, options: WaitOptions = {}): Promise<string | null> {
        return this.session.owner.page.element(menuItemSelector, label).attribute("title", options);
    }

    /** The line of the open context menu that names the directory transfers go to, null when it has none. */
    async transferTarget(): Promise<string | null> {
        return (await this.session.owner.page.byTestId(transferTargetId).texts())[0] ?? null;
    }

    /** Whether nothing of the line that transferTarget() reads is cut off. */
    async showsWholeTransferTarget(): Promise<boolean> {
        return this.session.owner.page.evaluate<boolean>(`(() => {
            const line = document.querySelector(${JSON.stringify(byTestId(transferTargetId))});
            const text = document.createRange();
            text.selectNodeContents(line);
            const [shown, whole] = [line.parentElement.getBoundingClientRect(), text.getBoundingClientRect()];
            return line.scrollWidth <= line.clientWidth && whole.right <= shown.right && whole.bottom <= shown.bottom;
        })()`);
    }

    /** Clicks the entry of the context menu that is open. */
    chooseMenuEntry(label: string, options: WaitOptions = {}): Promise<void> {
        return this.session.owner.page.element(menuItemSelector, label).click(options);
    }

    /**
     * Opens a file of the remote side with "Open in Editor", like openInEditor().
     *
     * @param directory The directory the remote side lists, the file's path is made from it.
     * @param caption What the document's tab tooltip says: user@host:/path.
     */
    async openRemoteInEditor(directory: string, name: string, caption: string, options: WaitOptions = {}): Promise<DocumentEditor> {
        await this.openRemoteMenu(name, options);
        await this.chooseMenuEntry(openInEditorLabel, options);
        return documentEditor(this.session.owner, `${directory}/${name}`, caption);
    }

    /**
     * Opens a local file with "Open in Editor" from its context menu, after bringing the file explorer's tab to the
     * front. Resolves its document, which is open once the file was read; a file that cannot be opened shows a dialog
     * instead.
     *
     * @param directory The directory the local side lists, the file's path is made from it.
     */
    async openInEditor(directory: string, name: string, options: WaitOptions = {}): Promise<DocumentEditor> {
        await this.session.owner.page.element(dockTabLabelSelector, fileExplorerTabLabel).click(options);
        const item = this.localItem(name);
        await item.click(options);
        await item.rightClick(options);
        await this.session.owner.page.element(menuItemSelector, openInEditorLabel).click(options);
        return documentEditor(this.session.owner, `${directory}/${name}`);
    }

    /** The origins of the sides from the left column to the right one. */
    async originsByColumn(): Promise<Origin[]> {
        return (await this.columns()).map((column) => column.origin);
    }

    /** The sides from the left column to the right one, by their place in the order they were made. */
    async sidesByColumn(): Promise<number[]> {
        return (await this.columns()).map((column) => column.index);
    }

    /** Picks an origin for that column in the menu its side opens from the path bar. */
    async showOrigin(column: number, origin: Origin, options: WaitOptions = {}): Promise<void> {
        const side = await this.sideIn(column);
        await side.element(originChipSelector).click(options);
        await side.element(originMenuLabelSelector, originLabels[origin]).click(options);
    }

    /** Swaps the columns in the origin menu of the side in that column. */
    async swapSides(column: number, options: WaitOptions = {}): Promise<void> {
        const side = await this.sideIn(column);
        await side.element(originChipSelector).click(options);
        await side.element(`.nui-file-grid-path-bar ${swapEntrySelector} button`).click(options);
    }

    /** Why the side in that column cannot show an origin, empty when it can. */
    async originRefusal(column: number, origin: Origin): Promise<string> {
        const side = await this.sideIn(column);
        const labels = await side.element(originMenuLabelSelector).texts();
        const item = side.element(originMenuItemSelector).at(labels.indexOf(originLabels[origin]));
        if (!(await item.hasAttribute("disabled")))
            return "";
        return (await item.element(originReasonSelector).texts()).join("");
    }

    /** Whether the origin menu of the side in that column offers to swap the columns. */
    async offersSwap(column: number): Promise<boolean> {
        const [style] = await (await this.sideIn(column)).element(`.nui-file-grid-path-bar ${swapEntrySelector}`).attributes("style");
        return !hiddenStyle.test(style ?? "");
    }

    /** Picks a view in the View menu of the local side. */
    async showLocalView(view: View, options: WaitOptions = {}): Promise<void> {
        await this.element.element(sideSelector).at(0).element(dropdownMenuSelector, viewMenuLabel).click(options);
        await this.chooseMenuEntry(view, options);
    }

    /** The widths of the local side's table view and its columns, once the page has drawn the latest changes. */
    async localTableWidths(): Promise<TableWidths> {
        const {page} = this.session.owner;
        const table = this.element.element(sideSelector).at(0).element(tableSelector);
        await page.nextFrames();
        const [tableBox] = await table.boxes();
        const cells = await table.element(tableHeaderCellSelector).boxes();
        return {table: tableBox.width, columns: cells.map((cell) => cell.width)};
    }

    /** Drags the right edge of a column of the local side's table view, columns counted from 0. */
    async dragLocalTableColumn(column: number, distance: number): Promise<void> {
        const table = this.element.element(sideSelector).at(0).element(tableSelector);
        const cell = (await table.element(tableHeaderCellSelector).boxes())[column];
        const x = cell.x + cell.width - 2;
        const y = cell.y + cell.height / 2;
        await this.session.owner.page.drag(x, y, x + distance, y);
    }

    /** Drags the handle between the sides one pixel at a time, to the right with a positive distance. */
    async dragSideHandle(distance: number): Promise<void> {
        const [handle] = await this.element.element(sideHandleSelector).boxes();
        const x = handle.x + handle.width / 2;
        const y = handle.y + handle.height / 2;
        await this.session.owner.page.drag(x, y, x + distance, y, Math.abs(distance));
    }

    /** Opens the origin menu in the path bar of the side in that column and reads its entries from top to bottom. */
    async originMenuLabels(column: number, options: WaitOptions = {}): Promise<string[]> {
        const side = await this.sideIn(column);
        await side.element(originChipSelector).click(options);
        const labels = await side.element(originMenuLabelSelector).texts();
        await this.session.owner.page.press("Escape");
        return labels;
    }

    private iconsExpression(side: number): string {
        return `document.querySelectorAll("${sideSelector}")[${side}].querySelector("${iconsSelector}")`;
    }

    /** The side a column shows. */
    private async sideIn(column: number): Promise<PageElement> {
        return this.element.element(sideSelector).at((await this.columns())[column].index);
    }

    /** The sides shown from the left column to the right one, with their place among the sides in the page. */
    private async columns(): Promise<Array<{origin: Origin; index: number}>> {
        const sides = this.element.element(sideSelector);
        const styles = await sides.attributes("style");
        const columns = await Promise.all(
            styles.map(async (style, index) => ({
                origin: ((await sides.at(index).element(remoteOriginSelector).exists()) ? "remote" : "local") as Origin,
                index,
                isShown: !hiddenStyle.test(style ?? ""),
                order: Number(/order:\s*(\d+)/.exec(style ?? "")?.[1] ?? 0),
            })),
        );
        return columns.filter((column) => column.isShown).sort((first, second) => first.order - second.order);
    }
}

/** The transfer rate limit in the header of the operation queue: its button and the popup it opens. */
export class TransferLimit {
    readonly element: PageElement;

    constructor(queue: PageElement) {
        this.element = queue.byTestId(transferLimitId);
    }

    /** Whether the limit is switched on. */
    isOn(options: WaitOptions = {}): Promise<boolean> {
        return this.element.hasAttribute(enabledAttribute, options);
    }

    /** Waits until the limit is switched on, or off. */
    waitForOn(expected: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(enabledAttribute, expected, options);
    }

    /** What the button says: the limited directions with their rates, or that the limit is off. */
    async text(options: WaitOptions = {}): Promise<string> {
        return (await this.element.byTestId(transferLimitButtonId).attribute("title", options)) ?? "";
    }

    /** The switch of the popup, there to click while the popup is open. */
    switch(): PageElement {
        return this.element.byTestId(transferLimitSwitchId);
    }

    /** Opens the popup with the button and clicks its switch. The popup stays open. */
    async toggle(options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(transferLimitButtonId).click(options);
        await this.switch().click(options);
    }
}

/** The queue of transfers and other file operations. */
export class OperationQueue extends SessionComponent {
    get transferLimit(): TransferLimit {
        return new TransferLimit(this.element);
    }
}

/** The File Tracking panel. */
export class FileTracking extends SessionComponent {
    /** The outliner row of a document open in the editor, by its file name. */
    documentRow(name: string): PageElement {
        return this.element.element(`[data-ft-document][data-ft-name=${JSON.stringify(name)}]`);
    }

    /** Selects the row of a document and clicks an action of its detail: "show-in-editor", "close-document". */
    async documentAction(name: string, action: "show-in-editor" | "reveal-on-server" | "close-document", options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileTrackingTabLabel).click(options);
        await this.documentRow(name).click(options);
        await this.element.element(`[data-ft-detail="watch"][data-ft-document] [data-ft-action="${action}"]`).click(options);
    }

    /** The outliner row of a local copy of a document, by its file name. */
    backupRow(name: string): PageElement {
        return this.element.element(`[data-ft-backup-id][data-ft-name=${JSON.stringify(name)}]`);
    }

    /** Selects the row of a local copy of a document and clicks an action of its detail. */
    async backupAction(name: string, action: BackupAction, options: WaitOptions = {}): Promise<void> {
        await this.session.owner.page.element(dockTabLabelSelector, fileTrackingTabLabel).click(options);
        await this.backupRow(name).click(options);
        await this.element.element(`[data-ft-detail="backup"] [data-ft-action="${action}"]`).click(options);
    }
}

/** The File Tracking actions of a local copy of a document. */
export type BackupAction = "open-backup" | "show-folder" | "delete-backup";

/** The command history. */
export class CommandHistory extends SessionComponent {}

/** The command snippets. */
export class CommandSnippets extends SessionComponent {}
