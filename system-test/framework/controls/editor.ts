// The documents open in the editor: their tabs, opened from the file explorer, and what a test does with one.
import {byAttribute, byTestId} from "../page.ts";
import type {MentionOptions, PageElement, PageOwner, WaitOptions} from "../page.ts";

const documentEditorId = "document-editor";
const textId = "document-text";
const saveButtonId = "document-save";
const readOnlyId = "document-read-only";
const saveConflictId = "document-save-conflict";
const saveFailedId = "document-save-failed";
const retryId = "document-save-retry";
const notConnectedId = "document-not-connected";
const restoredBackupId = "document-restored-backup";
const connectionAttribute = "data-test-connection";
const overwriteId = "document-overwrite";
const reloadId = "document-reload";
const saveStateId = "document-save-state";
const findId = "document-find";
const hexViewId = "document-hex";
const hexFindId = "hex-find";
const hexGoToId = "hex-go-to";
const goToOffsetId = "document-go-to-offset";
const pathAttribute = "path";
const dirtyAttribute = "data-test-dirty";
const documentIdAttribute = "data-test-document-id";
const answeredSavesAttribute = "data-test-answered-saves";
/** Lumino puts the path of a document tab into its title attribute and the dirty mark into data-dirty. */
const tabSelector = ".lm-TabBar-tab";
const tabDirtyAttribute = "data-dirty";
const tabSavingAttribute = "data-saving";
/** Lumino gives this class to the tab shown in its tab area. */
const shownTabClass = "lm-mod-current";
const tabCloseSelector = ".lm-TabBar-tabCloseIcon";
const tabBarSelector = ".lm-TabBar";
const tabLabelSelector = ".lm-TabBar-tabLabel";

/**
 * What the banner of a remote document whose server is not connected tells: "reconnecting" while its session tries
 * to get the connection back, "not-connected" when it does not.
 */
/** Refused: the session is connected, but the backend does not save the document through it yet. */
export type ConnectionBanner = "reconnecting" | "not-connected" | "refused";

/** The input of the input dialog the frontend names AskDialog, where a remote document's Save as asks for its path. */
const saveAsInputSelector = byTestId("input-dialog-input", {dialog: "AskDialog"});

/** One open document, by the path it was opened from. */
export class DocumentEditor {
    readonly owner: PageOwner;
    readonly path: string;
    /** What its tab's tooltip says: the path, or user@host:/path for a file on a server. */
    readonly caption: string;
    /** The root element of the document's view. */
    readonly element: PageElement;

    constructor(owner: PageOwner, path: string, caption: string = path) {
        this.owner = owner;
        this.path = path;
        this.caption = caption;
        this.element = owner.page.byTestId(documentEditorId, {[pathAttribute]: path});
    }

    /** The id the editor gave the document. */
    async documentId(options: WaitOptions = {}): Promise<string> {
        return (await this.element.attribute(documentIdAttribute, options)) ?? "";
    }

    /** Waits until the view of the document is in the page. */
    async waitUntilOpen(options: WaitOptions = {}): Promise<void> {
        await this.element.waitForCount(1, options);
    }

    /** Whether the document is in the page, shown or not. */
    isOpen(): Promise<boolean> {
        return this.element.exists();
    }

    /** Whether the document has unsaved changes. */
    isDirty(options: WaitOptions = {}): Promise<boolean> {
        return this.element.hasAttribute(dirtyAttribute, options);
    }

    /** Waits until the document has unsaved changes, or none. */
    waitForDirty(expected: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(dirtyAttribute, expected, options);
    }

    /** The tab of the document in the dock. */
    tab(): PageElement {
        return this.owner.page.element(`${tabSelector}${byAttribute("title", this.caption)}`);
    }

    /** Waits until the tab of the document is the one shown in its tab area. */
    waitUntilShown(options: WaitOptions = {}): Promise<void> {
        return this.tab().waitForClass(shownTabClass, options);
    }

    /** Whether the tab of the document is the one shown in its tab area right now. */
    async isShown(): Promise<boolean> {
        return ((await this.tab().attribute("class")) ?? "").split(" ").includes(shownTabClass);
    }

    /** Brings the document to the front with a click on its tab. */
    show(options: WaitOptions = {}): Promise<void> {
        return this.tab().click(options);
    }

    /** Closes the document with the × of its tab and waits until its view is gone. */
    async close(options: WaitOptions = {}): Promise<void> {
        await this.requestClose(options);
        await this.element.waitForCount(0, options);
    }

    /** Clicks the × of its tab, which asks first when the document has unsaved changes. */
    requestClose(options: WaitOptions = {}): Promise<void> {
        return this.tab().element(tabCloseSelector).click(options);
    }

    /** The labels of the tabs in the tab area of the document's tab, in their order. */
    tabAreaLabels(): Promise<string[]> {
        const tab = `${tabSelector}${byAttribute("title", this.caption)}`;
        return this.owner.page.evaluate<string[]>(
            `[...document.querySelector(${JSON.stringify(tab)}).closest("${tabBarSelector}")
                .querySelectorAll("${tabLabelSelector}")].map((label) => label.textContent)`,
        );
    }

    /** Whether the tab shows the dirty mark. */
    tabIsDirty(options: WaitOptions = {}): Promise<boolean> {
        return this.tab().hasAttribute(tabDirtyAttribute, options);
    }

    /** Whether it opened read-only, with the lock in place of Save. */
    isReadOnly(): Promise<boolean> {
        return this.element.byTestId(readOnlyId).exists();
    }

    /** Waits until Monaco tells that the text takes no edits, which it does at an attempt to edit a read-only text. */
    waitForReadOnlyRefusal(options: WaitOptions = {}): Promise<void> {
        return this.element.element(".monaco-editor-overlaymessage").waitForCount(1, options);
    }

    /** The text the editor shows, its lines from top to bottom: for short texts, which it shows whole. */
    shownText(): Promise<string> {
        const lines = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} .view-line`;
        return this.owner.page.evaluate<string>(`[...document.querySelectorAll(${JSON.stringify(lines)})]
            .sort((first, second) => parseFloat(first.style.top) - parseFloat(second.style.top))
            .map((line) => line.textContent.replaceAll("\\u00a0", " "))
            .join("\\n")`);
    }

    /** Clicks into the text, goes to its end with the keyboard and types there. */
    async typeAtEnd(text: string, options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(textId).click(options);
        await this.owner.page.press("Control+End");
        await this.owner.page.insertText(text);
    }

    /** Types where the focus is, without moving it. */
    type(text: string): Promise<void> {
        return this.owner.page.insertText(text);
    }

    /** Presses the keys where the focus is, a chord like "Enter" or "Control+Z". */
    press(chord: string): Promise<void> {
        return this.owner.page.press(chord);
    }

    /** Clicks into the text and presses the keys there, a chord like "Control+Z". */
    async pressInText(chord: string, options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(textId).click(options);
        await this.owner.page.press(chord);
    }

    /**
     * Replaces every match of find with replacement through Monaco's find widget: Ctrl+H, the find text, Tab to the
     * replacement, Ctrl+Alt+Enter for Replace All.
     */
    async replaceAll(find: string, replacement: string, options: WaitOptions = {}): Promise<void> {
        await this.pressInText("Control+H", options);
        await this.owner.page.insertText(find);
        await this.owner.page.press("Tab");
        await this.owner.page.insertText(replacement);
        await this.owner.page.press("Control+Alt+Enter");
    }

    /** Runs a command of Monaco's command palette by its name, as F1, the name and Enter do. */
    async runCommand(name: string): Promise<void> {
        await this.owner.page.press("F1");
        await this.owner.page.insertText(name);
        await this.owner.page.press("Enter");
    }

    /** The mode the document is shown in: "text", "raw" or "hex". */
    mode(): Promise<string | null> {
        return this.element.attribute("data-test-mode");
    }

    /** The mode whose tab the bar's mode strip selects: "text", "raw" or "hex". */
    async selectedModeTab(): Promise<string | null> {
        for (const mode of modes) {
            if ((await this.element.byTestId(`document-mode-${mode}`).attribute("aria-selected")) === "true")
                return mode;
        }
        return null;
    }

    /** Clicks the mode strip's tab of the mode. */
    chooseMode(mode: Mode, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-mode-${mode}`).click(options);
    }

    /** Waits until the document is shown in the mode. */
    waitForMode(mode: Mode, options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute("data-test-mode", mode, options);
    }

    /** Whether the mode strip's tab of the mode is disabled. */
    modeDisabled(mode: Mode): Promise<boolean> {
        return this.element.byTestId(`document-mode-${mode}`).hasAttribute("disabled");
    }

    /** Waits until the mode strip's tab of the mode is disabled, or enabled. */
    waitForModeDisabled(mode: Mode, disabled: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-mode-${mode}`).waitForAttribute("disabled", disabled, options);
    }

    /** Starts noting whether the mode strip's tab of the mode is ever disabled, for modeTabWasDisabled. */
    async recordModeTabDisabled(mode: "text" | "raw"): Promise<void> {
        const tab = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(`document-mode-${mode}`)}`;
        await this.owner.page.evaluate(`(() => {
            const tab = document.querySelector(${JSON.stringify(tab)});
            globalThis.__modeTabWasDisabled = false;
            globalThis.__modeTabObserver?.disconnect();
            globalThis.__modeTabObserver = new MutationObserver(() => {
                if (tab.hasAttribute("disabled"))
                    globalThis.__modeTabWasDisabled = true;
            });
            globalThis.__modeTabObserver.observe(tab, {attributes: true, attributeFilter: ["disabled"]});
        })()`);
    }

    /** Whether the tab was disabled since recordModeTabDisabled, which stops noting it. */
    modeTabWasDisabled(): Promise<boolean> {
        return this.owner.page.evaluate<boolean>(`(() => {
            globalThis.__modeTabObserver?.disconnect();
            return globalThis.__modeTabWasDisabled === true;
        })()`);
    }

    /** The tooltip of the mode strip's tab of the mode. */
    async modeTooltip(mode: Mode): Promise<string> {
        return (await this.element.byTestId(`document-mode-${mode}`).attribute("title")) ?? "";
    }

    /** Waits until the confirm before a switch to the mode is open, or closed. */
    waitForSwitchConfirm(to: "text" | "raw", open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.element(`${byTestId(`document-switch-to-${to}`)}:popover-open`).waitForCount(open ? 1 : 0, options);
    }

    /** Waits until the confirm before Raw text goes to Text tells how many lines take the ending. */
    async waitForSwitchToTextEffect(lines: number, ending: "LF" | "CRLF", options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("document-switch-to-text-effect").waitForMention([String(lines), ending], options);
    }

    /** Whether the confirm before Raw text goes to Text says nothing about the line endings. */
    switchToTextEffectHidden(): Promise<boolean> {
        return this.element.byTestId("document-switch-to-text-effect").hasAttribute("hidden");
    }

    /** Waits until the focus is in the document's text. */
    async waitForTextFocused(options: WaitOptions = {}): Promise<void> {
        const text = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(textId)}`;
        await this.owner.page.waitFor<boolean>(
            `document.querySelector(${JSON.stringify(text)})?.contains(document.activeElement) ? true : null`,
            "the focus in the text",
            options,
        );
    }

    /** Clicks the button of the confirm that switches to the mode. */
    confirmSwitch(to: "text" | "raw", options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-switch-to-${to}-confirm`).click(options);
    }

    /** Clicks the button of the confirm that stays in the mode shown. */
    cancelSwitch(to: "text" | "raw", options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-switch-to-${to}-cancel`).click(options);
    }

    /** The label of the confirm's button that stays in the mode shown. */
    async switchCancelText(to: "text" | "raw"): Promise<string> {
        return (await this.element.byTestId(`document-switch-to-${to}-cancel`).texts())[0] ?? "";
    }

    /** The Hex view of the document. */
    hexView(): PageElement {
        return this.element.byTestId(hexViewId);
    }

    /** Waits until the Hex view's cursor is on the byte at the offset. */
    waitForHexCursor(offset: number, options: WaitOptions = {}): Promise<void> {
        return this.hexView().waitForAttribute("data-test-cursor", String(offset), options);
    }

    /** Waits until the Hex view shows this many bytes per row. */
    waitForBytesPerRow(count: 8 | 16, options: WaitOptions = {}): Promise<void> {
        return this.hexView().waitForAttribute("data-test-bytes-per-row", String(count), options);
    }

    /** The rows the Hex view shows, in the order of their offsets, each as its offset, hex digits and ASCII column. */
    hexRows(): Promise<HexRow[]> {
        return this.owner.page.evaluate<HexRow[]>(this.hexRowsExpression());
    }

    /** Waits until the Hex view shows these rows. */
    async waitForHexRows(rows: HexRow[], options: WaitOptions = {}): Promise<void> {
        const expected = JSON.stringify(rows);
        await this.owner.page.waitFor<boolean>(
            `JSON.stringify(${this.hexRowsExpression()}) === ${JSON.stringify(expected)} ? true : null`,
            `the hex rows ${expected}`,
            options,
        );
    }

    /** Waits until the Hex view shows these rows first, whatever follows them. */
    async waitForFirstHexRows(rows: HexRow[], options: WaitOptions = {}): Promise<void> {
        const expected = JSON.stringify(rows);
        await this.owner.page.waitFor<boolean>(
            `JSON.stringify(${this.hexRowsExpression()}.slice(0, ${rows.length})) === ${JSON.stringify(expected)} ? true : null`,
            `the first hex rows ${expected}`,
            options,
        );
    }

    private hexRowsExpression(): string {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return `(() => {
            const view = document.querySelector(${JSON.stringify(view)});
            const text = (row, id) => row.querySelector(\`[data-test-id="\${id}"]\`).textContent;
            return [...(view?.querySelectorAll('[data-test-id="hex-row"]') ?? [])].filter((row) => !row.hidden)
                .map((row) => ({offset: text(row, "hex-row-offset"), hex: text(row, "hex-row-bytes"), ascii: text(row, "hex-row-ascii")}))
                .sort((first, second) => parseInt(first.offset, 16) - parseInt(second.offset, 16));
        })()`;
    }

    /** Whether the Hex view's row at the offset lies wholly inside the view's box. */
    hexRowInView(offset: string): Promise<boolean> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return this.owner.page.evaluate<boolean>(`(() => {
            const view = document.querySelector(${JSON.stringify(view)});
            const row = [...(view?.querySelectorAll('[data-test-id="hex-row"]') ?? [])]
                .find((row) => !row.hidden && row.querySelector('[data-test-id="hex-row-offset"]').textContent === ${JSON.stringify(offset)});
            if (!row) return false;
            const box = row.getBoundingClientRect();
            const bounds = view.getBoundingClientRect();
            return box.top >= bounds.top && box.bottom <= bounds.top + view.clientHeight; })()`);
    }

    /** Waits until the focus is on the mode strip's tab of the mode. */
    async waitForModeTabFocused(mode: Mode, options: WaitOptions = {}): Promise<void> {
        const tab = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(`document-mode-${mode}`)}`;
        await this.owner.page.waitFor<boolean>(
            `document.activeElement === document.querySelector(${JSON.stringify(tab)}) ? true : null`,
            `the focus on the ${mode} tab`,
            options,
        );
    }

    /** Puts the focus on the mode strip's tab of the mode without selecting it, as Tab would. */
    async focusModeTab(mode: Mode): Promise<void> {
        const tab = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(`document-mode-${mode}`)}`;
        await this.owner.page.evaluate(`document.querySelector(${JSON.stringify(tab)}).focus()`);
    }

    /** How many row elements the Hex view has, shown or not. */
    hexRowElementCount(): Promise<number> {
        return this.hexView().byTestId("hex-row").count();
    }

    /**
     * A place on the byte at the offset in the Hex view, in its hex digits or in the ASCII column, once shown: its
     * center, or this many characters right of its left edge.
     */
    private hexBytePoint(offset: number, pane: HexPane, options: WaitOptions, characters?: number): Promise<{x: number; y: number}> {
        const across = characters === undefined ? "box.width / 2" : `${characters} * box.width / ${pane === "bytes" ? 2 : 1}`;
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return this.owner.page.waitFor<{x: number; y: number}>(
            `(() => { const view = document.querySelector(${JSON.stringify(view)});
                const perRow = Number(view?.getAttribute("data-test-bytes-per-row"));
                const start = ${offset} - ${offset} % perRow;
                const offsetText = start.toString(16).toUpperCase().padStart(8, "0");
                const row = [...(view?.querySelectorAll('[data-test-id="hex-row"]') ?? [])]
                    .find((row) => !row.hidden && row.querySelector('[data-test-id="hex-row-offset"]').textContent === offsetText);
                const cell = row?.querySelector('[data-test-id="hex-row-${pane}"]').children[${offset} - start];
                if (!cell) return null;
                const box = cell.getBoundingClientRect();
                return {x: box.left + ${across}, y: box.top + box.height / 2}; })()`,
            `the byte at ${offset} in the hex view`,
            options,
        );
    }

    /** Clicks the byte at the offset in the Hex view, in its hex digits or in the ASCII column. */
    async clickHexByte(offset: number, pane: HexPane = "bytes", options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options);
        await this.owner.page.clickAt(point.x, point.y);
    }

    /** Clicks the byte at the offset in the Hex view with Shift held. */
    async shiftClickHexByte(offset: number, pane: HexPane = "bytes", options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options);
        await this.owner.page.clickAt(point.x, point.y, "left", ["Shift"]);
    }

    /**
     * Drags with the mouse from one byte of the Hex view to another, both in sight, in the same pane: to its center,
     * or to this many characters right of its left edge.
     */
    async dragHexBytes(from: number, to: number, pane: HexPane = "bytes", toCharacters?: number, options: WaitOptions = {}): Promise<void> {
        const start = await this.hexBytePoint(from, pane, options);
        const end = await this.hexBytePoint(to, pane, options, toCharacters);
        await this.owner.page.drag(start.x, start.y, end.x, end.y);
    }

    /** Moves the held mouse onto a byte of the Hex view, this many characters right of its left edge or its center. */
    async moveHeldMouseToHexByte(offset: number, pane: HexPane = "bytes", characters?: number, options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options, characters);
        await this.owner.page.moveHeldMouseTo(point.x, point.y);
    }

    /** Moves the mouse onto a byte of the Hex view with no button held. */
    async moveMouseToHexByte(offset: number, pane: HexPane = "bytes", options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options);
        await this.owner.page.moveMouseTo(point.x, point.y);
    }

    /** The center of a byte of the Hex view in the viewport, once shown. */
    hexByteCenter(offset: number, pane: HexPane = "bytes", options: WaitOptions = {}): Promise<{x: number; y: number}> {
        return this.hexBytePoint(offset, pane, options);
    }

    /** Releases the held mouse on a byte of the Hex view, this many characters right of its left edge or its center. */
    async releaseMouseOnHexByte(offset: number, pane: HexPane = "bytes", characters?: number, options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options, characters);
        await this.owner.page.mouseUpAt(point.x, point.y);
    }

    /** Presses the mouse on a byte of the Hex view and holds it there, until the page's mouseUpAt. */
    async pressHexByte(offset: number, pane: HexPane = "bytes", options: WaitOptions = {}): Promise<void> {
        const point = await this.hexBytePoint(offset, pane, options);
        await this.owner.page.mouseDownAt(point.x, point.y);
    }

    /** A place a distance above or below the Hex view, in its middle; a distance of 0 is its center. */
    private pointByHex(side: "above" | "below", distance: number): Promise<{x: number; y: number}> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        const y = side === "above" ? `box.top - ${distance}` : `box.bottom + ${distance}`;
        return this.owner.page.evaluate<{x: number; y: number}>(
            `(() => { const box = document.querySelector(${JSON.stringify(view)}).getBoundingClientRect();
                return {x: box.left + box.width / 2, y: ${distance} === 0 ? box.top + box.height / 2 : ${y}}; })()`,
        );
    }

    /** Moves the held mouse a distance above or below the Hex view; 0 moves it to the view's center. */
    async moveHeldMouseByHex(side: "above" | "below", distance: number): Promise<void> {
        const point = await this.pointByHex(side, distance);
        await this.owner.page.moveHeldMouseTo(point.x, point.y);
    }

    /** Releases the held mouse a distance above or below the Hex view; 0 releases it at the view's center. */
    async releaseMouseByHex(side: "above" | "below", distance: number): Promise<void> {
        const point = await this.pointByHex(side, distance);
        await this.owner.page.mouseUpAt(point.x, point.y);
    }

    /** How far the Hex view is scrolled, in pixels. */
    hexScrollTop(): Promise<number> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return this.owner.page.evaluate<number>(`document.querySelector(${JSON.stringify(view)}).scrollTop`);
    }

    /** The Hex view's selection as its test attribute gives it: "begin-end", or "none". */
    hexSelectionText(): Promise<string | null> {
        return this.hexView().attribute("data-test-selection");
    }

    /** Waits until this many bytes of the pane are tinted as selected in the rows the Hex view shows. */
    waitForHexSelectedCount(pane: HexPane, count: number, options: WaitOptions = {}): Promise<void> {
        return this.waitForHexTintCount(pane, "hex-selected", count, options);
    }

    /** Waits until this many bytes of the pane are tinted as find matches in the rows the Hex view shows. */
    waitForHexMatchCount(pane: HexPane, count: number, options: WaitOptions = {}): Promise<void> {
        return this.waitForHexTintCount(pane, "hex-match", count, options);
    }

    private async waitForHexTintCount(pane: HexPane, tint: string, count: number, options: WaitOptions): Promise<void> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        await this.owner.page.waitFor<boolean>(
            `[...document.querySelectorAll(${JSON.stringify(view)} + ' [data-test-id="hex-row"]:not([hidden]) [data-test-id="hex-row-${pane}"] .${tint}')].length === ${count} ? true : null`,
            `${count} bytes tinted ${tint} in the ${pane} pane`,
            options,
        );
    }

    /** Waits until the Hex view's find widget is shown, or hidden. */
    waitForHexFind(open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(hexFindId).waitForAttribute("hidden", !open, options);
    }

    /** Chooses hex or text in the open find widget and types the text into its field instead of what it held. */
    async findInHex(text: string, as: "hex" | "text", options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(`hex-find-${as}`).click(options);
        await this.element.byTestId("hex-find-input").click(options);
        await this.press("Control+A");
        await this.type(text);
    }

    /** Waits until the find widget tells where the match is, "2 of 3", or why there is none. */
    waitForHexFindCount(text: string, options: WaitOptions = {}): Promise<void> {
        return this.element.element(byTestId("hex-find-count"), text).waitForCount(1, options);
    }

    /** Waits until the find widget's previous and next buttons are enabled, or disabled. */
    async waitForHexFindStepEnabled(enabled: boolean, options: WaitOptions = {}): Promise<void> {
        for (const button of ["previous", "next"]) {
            await this.element.byTestId(`hex-find-${button}`).waitForAttribute("disabled", !enabled, options);
        }
    }

    /** Whether the byte's middle in the pane can be seen right now, not covered by a widget over the Hex view. */
    async hexByteUncovered(offset: number, pane: HexPane = "bytes"): Promise<boolean> {
        const {x, y} = await this.hexByteCenter(offset, pane);
        return this.owner.page.evaluate<boolean>(
            `document.elementFromPoint(${x}, ${y})?.closest('[data-test-id="hex-row-${pane}"]') != null`,
        );
    }

    /** Whether the find widget lies wholly within the Hex view's width right now. */
    hexFindWithinView(): Promise<boolean> {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        return this.owner.page.evaluate<boolean>(`(() => {
            const find = document.querySelector(${JSON.stringify(`${editor} ${byTestId(hexFindId)}`)}).getBoundingClientRect();
            const view = document.querySelector(${JSON.stringify(`${editor} ${byTestId(hexViewId)}`)}).getBoundingClientRect();
            return find.left >= view.left && find.right <= view.right; })()`);
    }

    /** Clicks a button of the find widget. */
    clickHexFind(button: "previous" | "next" | "close", options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`hex-find-${button}`).click(options);
    }

    /** Clicks the bar's Go to offset. */
    goToOffset(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(goToOffsetId).click(options);
    }

    /** Waits until the Go to offset field is shown, or hidden. */
    waitForHexGoTo(open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(hexGoToId).waitForAttribute("hidden", !open, options);
    }

    /** Waits until the Go to offset field tells why it did not go, with a mention of every part. */
    async waitForGoToRefusal(parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("hex-go-to-refusal").waitForMention(parts, options);
    }

    /** Waits until the Hex view selects the bytes from begin up to end, without end; null for no selection. */
    waitForHexSelection(range: {begin: number; end: number} | null, options: WaitOptions = {}): Promise<void> {
        const value = range === null ? "none" : `${range.begin}-${range.end}`;
        return this.hexView().waitForAttribute("data-test-selection", value, options);
    }

    /** Waits until the Hex view's selection begins before the offset and resolves it. */
    async waitForHexSelectionBefore(offset: number, options: WaitOptions = {}): Promise<{begin: number; end: number}> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return this.owner.page.waitFor<{begin: number; end: number}>(
            `(() => { const [begin, end] = (document.querySelector(${JSON.stringify(view)})?.getAttribute("data-test-selection") ?? "")
                    .split("-").map(Number);
                return begin < ${offset} ? {begin, end} : null; })()`,
            `a hex selection before ${offset}`,
            options,
        );
    }

    /** Waits until the Hex view's selection reaches past the offset and resolves it. */
    async waitForHexSelectionPast(offset: number, options: WaitOptions = {}): Promise<{begin: number; end: number}> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        return this.owner.page.waitFor<{begin: number; end: number}>(
            `(() => { const [begin, end] = (document.querySelector(${JSON.stringify(view)})?.getAttribute("data-test-selection") ?? "")
                    .split("-").map(Number);
                return end > ${offset} ? {begin, end} : null; })()`,
            `a hex selection past ${offset}`,
            options,
        );
    }

    /** Waits until the cursor of the Hex view is in the pane, the one Ctrl+C copies from. */
    waitForHexPane(pane: HexPane, options: WaitOptions = {}): Promise<void> {
        return this.hexView().waitForAttribute("data-test-pane", pane, options);
    }

    /** Presses Ctrl+C in the Hex view and resolves what the clipboard took. */
    async copyFromHex(options: WaitOptions = {}): Promise<string> {
        const before = Number(await this.hexView().attribute("data-test-copies"));
        await this.press("Control+C");
        await this.hexView().waitForAttribute("data-test-copies", String(before + 1), options);
        return this.owner.page.clipboardText();
    }

    /** Waits until the focus is in the Hex view. */
    async waitForHexFocused(options: WaitOptions = {}): Promise<void> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        await this.owner.page.waitFor<boolean>(
            `document.activeElement === document.querySelector(${JSON.stringify(view)}) ? true : null`,
            "the focus in the hex view",
            options,
        );
    }

    /** Waits until the focus left the Hex view for an element after it in the page, or before it. */
    async waitForHexFocusLeft(direction: "forward" | "back", options: WaitOptions = {}): Promise<void> {
        const view = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexViewId)}`;
        const side = direction === "forward" ? "Node.DOCUMENT_POSITION_FOLLOWING" : "Node.DOCUMENT_POSITION_PRECEDING";
        await this.owner.page.waitFor<boolean>(
            `(() => { const view = document.querySelector(${JSON.stringify(view)});
                const active = document.activeElement;
                return active !== null && active !== document.body && active !== view
                    && (view.compareDocumentPosition(active) & ${side}) !== 0 ? true : null; })()`,
            `the focus ${direction === "forward" ? "after" : "before"} the hex view`,
            options,
        );
    }

    /** Waits until the focus is in the Hex view's find widget. */
    async waitForHexFindFocused(options: WaitOptions = {}): Promise<void> {
        const find = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(hexFindId)}`;
        await this.owner.page.waitFor<boolean>(
            `document.querySelector(${JSON.stringify(find)})?.contains(document.activeElement) ? true : null`,
            "the focus in the hex find widget",
            options,
        );
    }

    /** How screen readers find the Hex view: its role, the test ids its description is made of, its live region. */
    hexAccessibility(): Promise<{role: string | null; describedBy: string[]; live: string | null; atomic: string | null}> {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        return this.owner.page.evaluate(`(() => {
            const view = document.querySelector(${JSON.stringify(`${editor} ${byTestId(hexViewId)}`)});
            const region = document.querySelector(${JSON.stringify(`${editor} ${byTestId("hex-announcement")}`)});
            return {
                role: view.getAttribute("role"),
                describedBy: (view.getAttribute("aria-describedby") ?? "").split(" ")
                    .map((id) => document.getElementById(id)?.dataset.testId ?? "missing " + id),
                live: region.getAttribute("aria-live"),
                atomic: region.getAttribute("aria-atomic"),
            }; })()`);
    }

    /** Waits until the Hex view's description, read when the view takes the focus, mentions every part. */
    async waitForHexPosition(parts: string[], options: MentionOptions = {}): Promise<void> {
        await this.element.byTestId("hex-position").waitForMention(parts, options);
    }

    /** Whether the find widget's count speaks to screen readers: "polite", or "off" while the focus is elsewhere. */
    hexFindCountLive(): Promise<string | null> {
        return this.element.byTestId("hex-find-count").attribute("aria-live");
    }

    /** Waits until what the live region of the Hex view tells screen readers mentions every part. */
    async waitForHexAnnouncement(parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("hex-announcement").waitForMention(parts, options);
    }

    /** Starts noting every text the live region of the Hex view takes, for hexAnnouncements. */
    async recordHexAnnouncements(): Promise<void> {
        const region = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId("hex-announcement")}`;
        await this.owner.page.evaluate(`(() => {
            const region = document.querySelector(${JSON.stringify(region)});
            globalThis.__hexAnnouncements = [];
            globalThis.__hexAnnouncementObserver?.disconnect();
            // One task's changes arrive together, so each record gives the text it set.
            globalThis.__noteHexAnnouncements = (records) => {
                for (const record of records) {
                    if (record.type === "characterData")
                        globalThis.__hexAnnouncements.push(record.target.data);
                    for (const node of record.addedNodes)
                        globalThis.__hexAnnouncements.push(node.textContent);
                }
            };
            globalThis.__hexAnnouncementObserver = new MutationObserver(globalThis.__noteHexAnnouncements);
            globalThis.__hexAnnouncementObserver.observe(region, {childList: true, characterData: true, subtree: true});
        })()`);
    }

    /** The texts the live region of the Hex view took since recordHexAnnouncements, which stops noting them. */
    hexAnnouncements(): Promise<string[]> {
        return this.owner.page.evaluate<string[]>(`(() => {
            const observer = globalThis.__hexAnnouncementObserver;
            if (observer !== undefined) {
                globalThis.__noteHexAnnouncements(observer.takeRecords());
                observer.disconnect();
            }
            return globalThis.__hexAnnouncements ?? [];
        })()`);
    }

    /** Switches to the mode through its tab and the confirm, and waits until the document is shown in it. */
    async switchMode(to: "text" | "raw", options: WaitOptions = {}): Promise<void> {
        await this.chooseMode(to, options);
        await this.confirmSwitch(to, options);
        await this.waitForMode(to, options);
    }

    /**
     * Waits until the Raw text markers in the shown lines are these, each as its line and its text, in the order of
     * the lines: the labels after line ends ("1:CRLF", a lone CR before an empty line as "3:CR~") and the bytes of
     * the escapes ("2:E9"). Monaco renders decorations with their class names only, so this reads those.
     */
    waitForMarkers(endings: string[], escapes: string[], options: WaitOptions = {}): Promise<boolean> {
        const expected = JSON.stringify({endings, escapes});
        return this.owner.page.waitFor<boolean>(
            `(() => { const shown = ${this.shownMarkersScript()};
                return shown !== null && JSON.stringify({endings: shown.endings, escapes: shown.escapes}) === ${JSON.stringify(expected)}
                    ? true : null; })()`,
            `the markers ${expected}`,
            options,
        );
    }

    /**
     * Waits until the editor shows the line, by its number in the gutter, and resolves the numbers of the lines it
     * shows and its ending markers, as waitForMarkers writes them.
     */
    markersWithLine(line: number, options: WaitOptions = {}): Promise<{lines: number[]; endings: string[]}> {
        return this.owner.page.waitFor<{lines: number[]; endings: string[]}>(
            `(() => { const shown = ${this.shownMarkersScript()};
                return shown !== null && shown.lines.includes(${line}) ? {lines: shown.lines, endings: shown.endings} : null; })()`,
            `line ${line} to be shown`,
            options,
        );
    }

    /** Hovers the ending marker of the line and waits until Monaco's hover mentions every part. */
    async waitForEndingHover(line: number, parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.markerOfLine(".raw-text-ending", line, options);
        await this.element.element(`.view-line[data-test-line="${line}"] .raw-text-ending`).hover(options);
        await this.waitForHover(parts, options);
    }

    /** Hovers the escape box of the line and waits until Monaco's hover mentions every part. */
    async waitForEscapeHover(line: number, parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.markerOfLine(".raw-text-escape-label", line, options);
        await this.element.element(`.view-line[data-test-line="${line}"] .raw-text-escape-label`).hover(options);
        await this.waitForHover(parts, options);
    }

    /** Waits until a marker of the class is on the line, which also marks each view line with its number. */
    private markerOfLine(markerClass: string, line: number, options: WaitOptions): Promise<boolean> {
        return this.owner.page.waitFor<boolean>(
            `(() => { const shown = ${this.shownMarkersScript()};
                return shown !== null && document.querySelector(${JSON.stringify(`.view-line[data-test-line="${line}"] ${markerClass}`)}) !== null
                    ? true : null; })()`,
            `a marker ${markerClass} on line ${line}`,
            options,
        );
    }

    /** Waits until Monaco's hover in the editor mentions every part. */
    private async waitForHover(parts: string[], options: WaitOptions): Promise<void> {
        await this.element.element(".monaco-hover:not(.hidden) .hover-contents").waitForMention(parts, options);
    }

    /**
     * A script that resolves the numbers of the shown lines and their markers as "line:text" sorted by line, or null
     * without the editor. A view line's number is the gutter entry's at the same top; it is also written to the view
     * line as data-test-line, for selectors.
     */
    private shownMarkersScript(): string {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        return `(() => { const editor = document.querySelector(${JSON.stringify(editor)});
            if (!editor) return null;
            const markLines = () => {
                const numbers = new Map([...editor.querySelectorAll(".margin-view-overlays > div")].map((overlay) =>
                    [overlay.style.top, String(Number(overlay.querySelector(".line-numbers")?.textContent))]));
                for (const viewLine of editor.querySelectorAll(".view-line")) {
                    const line = numbers.get(viewLine.style.top) ?? "NaN";
                    if (viewLine.dataset.testLine !== line)
                        viewLine.dataset.testLine = line;
                }
            };
            // Monaco renders lines anew at any time: keep their numbers on them for selectors by line. Only the lines
            // and the gutter are watched, not the blinking cursor; the observer goes with the editor's elements.
            const watched = editor.querySelectorAll(".view-lines, .margin-view-overlays");
            if (!editor.__testLineMarker && watched.length === 2) {
                editor.__testLineMarker = new MutationObserver(markLines);
                for (const element of watched)
                    editor.__testLineMarker.observe(element, {subtree: true, childList: true, characterData: true, attributes: true, attributeFilter: ["style"]});
            }
            markLines();
            const lineOfView = (viewLine) => Number(viewLine.dataset.testLine);
            const lines = [...editor.querySelectorAll(".view-line")].map(lineOfView).sort((first, second) => first - second);
            const markers = (selector, text) => [...editor.querySelectorAll(selector)]
                .map((marker) => ({line: lineOfView(marker.closest(".view-line")), text: text(marker)}))
                .sort((first, second) => first.line - second.line)
                .map((marker) => marker.line + ":" + marker.text);
            return {
                lines,
                endings: markers(".raw-text-ending", (ending) =>
                    ending.textContent + (ending.classList.contains("raw-text-ending-ambiguous") ? "~" : "")),
                escapes: markers(".raw-text-escape-label", (escape) => escape.textContent),
            }; })()`;
    }

    /**
     * Narrows the document's view in steps until its bar folds the item away, without one until it folds any. At
     * every width on the way the bar has to fit. Resolves the last width before that, when it was not folded yet; from a
     * bar that folds it already, a width foldStep wider than now, which was not tried.
     */
    async narrowUntilFolded(item?: FoldableItem): Promise<number> {
        const folded = async () =>
            item === undefined ? this.barItem("bar-overflow").isVisible() : !(await this.barItem(item).isVisible());
        const [view] = await this.element.boxes();
        let width = Math.floor(view!.width);
        while (!(await folded())) {
            width -= foldStep;
            if (width < narrowestFold)
                throw new Error(`the bar does not fold ${item ?? "anything"} down to ${narrowestFold} px`);
            await this.setViewWidth(width);
            await this.owner.page.nextFrames();
            if (!(await this.barFits()))
                throw new Error(`the bar does not fit at ${width} px`);
        }
        return width + foldStep;
    }

    /** Opens the overflow menu and resolves the items it lists, closes it again. */
    async foldedItems(options: WaitOptions = {}): Promise<FoldableItem[]> {
        await this.barItem("bar-overflow").click(options);
        await this.waitForBarMenu(overflowMenuId, true, options);
        const listed: FoldableItem[] = [];
        for (const item of foldableItems) {
            if (await this.element.byTestId(`document-${item}-folded`).isVisible())
                listed.push(item);
        }
        await this.press("Escape");
        await this.waitForBarMenu(overflowMenuId, false, options);
        return listed;
    }

    /**
     * Makes the document's view narrower than 560 px, where the bar hides its less important items: drags a dock split
     * handle at one of its edges, and waits until it is that narrow.
     */
    async makeNarrow(options: WaitOptions = {}): Promise<void> {
        await this.dragEdgeTo(400, options);
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        await this.owner.page.waitFor<boolean>(
            `(document.querySelector(${JSON.stringify(editor)})?.getBoundingClientRect().width ?? 1e9) < 560 ? true : null`,
            "the document to be narrower than 560 px",
            options,
        );
    }

    /** Makes the document's view width pixels wide, give or take a few: drags a dock split handle at one of its edges. */
    async resizeTo(width: number, options: WaitOptions = {}): Promise<void> {
        await this.dragEdgeTo(width, options);
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        await this.owner.page.waitFor<boolean>(
            `Math.abs((document.querySelector(${JSON.stringify(editor)})?.getBoundingClientRect().width ?? 0) - ${width}) < 4 ? true : null`,
            `the document to be ${width} px wide`,
            options,
        );
    }

    /** Makes the document's view at least 900 px wide: drags a dock split handle at one of its edges. */
    async makeWide(options: WaitOptions = {}): Promise<void> {
        await this.dragEdgeTo(1000, options);
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        await this.owner.page.waitFor<boolean>(
            `(document.querySelector(${JSON.stringify(editor)})?.getBoundingClientRect().width ?? 0) >= 900 ? true : null`,
            "the document to be at least 900 px wide",
            options,
        );
    }

    /**
     * Drags the dock's split handle at the left edge of the document's view, or at its right edge when it has none at
     * the left, so the view becomes width pixels wide.
     */
    private async dragEdgeTo(width: number, options: WaitOptions): Promise<void> {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        const handle = await this.owner.page.waitFor<{x: number; y: number; target: number}>(
            `(() => { const view = document.querySelector(${JSON.stringify(editor)})?.getBoundingClientRect();
                if (!view || view.width === 0) return null;
                const handles = [...document.querySelectorAll(".lm-DockPanel-handle, .lm-SplitPanel-handle")].map((handle) => handle.getBoundingClientRect())
                    .filter((box) => box.height > 0 && box.top < view.bottom && box.bottom > view.top);
                const left = handles.find((box) => Math.abs(box.right - view.left) < 12);
                if (left) return {x: left.left + left.width / 2, y: view.top + view.height / 2, target: view.right - ${width}};
                const right = handles.find((box) => Math.abs(box.left - view.right) < 12);
                if (right) return {x: right.left + right.width / 2, y: view.top + view.height / 2, target: view.left + ${width}};
                return null; })()`,
            "a split handle at the left or right of the document",
            options,
        );
        await this.owner.page.drag(handle.x, handle.y, handle.target, handle.y);
    }

    /** Waits until the banner about a lone CR before an empty line is shown, or gone. */
    waitForLoneCrBanner(shown: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId("document-lone-cr").waitForCount(shown ? 1 : 0, options);
    }

    /** Waits until the banner about a lone CR before an empty line mentions every part. */
    async waitForLoneCrBannerText(parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("document-lone-cr").waitForMention(parts, options);
    }

    /** Clicks Go to line in the banner about a lone CR before an empty line. */
    goToLoneCr(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId("document-lone-cr-go-to-line").click(options);
    }

    /** Saves with Ctrl+S, which goes to the editor that has the focus. */
    pressSave(): Promise<void> {
        return this.owner.page.press("Control+S");
    }

    /** Starts Save as with Ctrl+Shift+S, which goes to the editor that has the focus. */
    pressSaveAs(): Promise<void> {
        return this.owner.page.press("Control+Shift+S");
    }

    /** Opens the menu of the arrow beside Save, once its first choice has the focus. */
    async openSaveMenu(options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("document-save-more").click(options);
        const choice = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId("document-save-as")}`;
        await this.owner.page.waitFor<boolean>(
            `document.activeElement === document.querySelector(${JSON.stringify(choice)}) ? true : null`,
            "the focus on Save As",
            options,
        );
    }

    /** Starts Save as through the menu of the arrow beside Save. */
    async chooseSaveAs(options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("document-save-more").click(options);
        await this.element.byTestId("document-save-as").click(options);
    }

    /** The text the path field of a remote document's Save as shows, once it is open. */
    async saveAsPathField(options: WaitOptions = {}): Promise<string> {
        await this.owner.page.element(`dialog[open] ${saveAsInputSelector}`).waitForCount(1, options);
        return this.owner.page.evaluate<string>(`document.querySelector(${JSON.stringify(`dialog[open] ${saveAsInputSelector}`)}).value`);
    }

    /** The label above the path field of a remote document's Save as, once it is open. */
    async saveAsPathLabel(options: WaitOptions = {}): Promise<string> {
        await this.owner.page.element(`dialog[open] ${saveAsInputSelector}`).waitForCount(1, options);
        return this.owner.page.evaluate<string>(
            `document.querySelector(${JSON.stringify(`dialog[open] ${saveAsInputSelector}`)}).closest(".input-dialog").querySelector(".input-dialog-label").textContent`,
        );
    }

    /** Puts path into the path field of a remote document's Save as and confirms it with Enter. */
    async enterSaveAsPath(path: string, options: WaitOptions = {}): Promise<void> {
        const page = this.owner.page;
        await page.element(`dialog[open] ${saveAsInputSelector}`).click(options);
        await page.press("Control+A");
        await page.insertText(path);
        await page.press("Enter");
        await page.element(`dialog[open] ${saveAsInputSelector}`).waitForCount(0, options);
    }

    /** The path the header shows. */
    async shownPath(options: WaitOptions = {}): Promise<string> {
        const shown = this.element.byTestId("document-path");
        await shown.waitForCount(1, options);
        return (await shown.texts())[0];
    }

    /** The same document under the path a Save as moved it to. */
    movedTo(path: string, caption: string = path): DocumentEditor {
        return new DocumentEditor(this.owner, path, caption);
    }

    /**
     * Saves with Ctrl+S and waits for the save's answer, for a save whose outcome looks like the state before it (a
     * conflict that stays).
     */
    async pressSaveAndWait(options: WaitOptions = {}): Promise<void> {
        const answered = Number(await this.element.attribute(answeredSavesAttribute, options));
        await this.pressSave();
        await this.element.waitForAttribute(answeredSavesAttribute, String(answered + 1), options);
    }

    /** Waits until a save conflict's banner took the header's place. */
    waitForSaveConflict(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(saveConflictId).waitForCount(1, options);
    }

    /** Whether a save conflict's banner is shown. */
    hasSaveConflict(): Promise<boolean> {
        return this.element.byTestId(saveConflictId).exists();
    }

    /** Waits until a failed save's banner took the header's place. */
    waitForSaveFailure(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(saveFailedId).waitForCount(1, options);
    }

    /** The text of a failed save's banner, which tells why. */
    async saveFailureText(options: WaitOptions = {}): Promise<string> {
        await this.waitForSaveFailure(options);
        return (await this.element.byTestId(saveFailedId).texts())[0] ?? "";
    }

    /** Whether a failed save's banner is shown. */
    hasSaveFailure(): Promise<boolean> {
        return this.element.byTestId(saveFailedId).exists();
    }

    /** Saves again with Retry of a failed save's banner. */
    retrySave(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(retryId).click(options);
    }

    /** What the banner about a server that is not connected tells, null when there is none. */
    async connectionBanner(): Promise<ConnectionBanner | null> {
        const banner = this.element.byTestId(notConnectedId);
        if (!(await banner.exists()))
            return null;
        return (await banner.attribute(connectionAttribute)) as ConnectionBanner;
    }

    /** Waits until the banner about a server that is not connected tells this, or until there is none for null. */
    waitForConnectionBanner(expected: ConnectionBanner | null, options: WaitOptions = {}): Promise<void> {
        if (expected === null)
            return this.element.byTestId(notConnectedId).waitForCount(0, options);
        return this.element
            .element(`${byTestId(notConnectedId)}${byAttribute(connectionAttribute, expected)}`)
            .waitForCount(1, options);
    }

    /** Waits until the banner of a document restored from a local backup shows, or until there is none. */
    waitForRestoredBanner(shown: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(restoredBackupId).waitForCount(shown ? 1 : 0, options);
    }

    /** What the banner of a document restored from a local backup tells, empty without one. */
    async restoredBannerText(): Promise<string> {
        return (await this.element.byTestId(restoredBackupId).texts()).join("");
    }

    /** Answers a save conflict with Overwrite, which writes the editor's text over the file. */
    overwrite(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(overwriteId).click(options);
    }

    /** Answers a save conflict with Reload, which replaces the editor's text with the file's. */
    reload(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(reloadId).click(options);
    }

    /** The Save button of the header. */
    saveButton(): PageElement {
        return this.element.byTestId(saveButtonId);
    }

    /** The text of the header's save state, empty when it shows none. */
    async saveStateText(): Promise<string> {
        return (await this.element.byTestId(saveStateId).texts())[0] ?? "";
    }

    /** Waits until the header shows a save that succeeded a moment ago, and resolves its text. */
    waitForSaved(options: WaitOptions = {}): Promise<string> {
        const saveState = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(saveStateId)}`;
        return this.owner.page.waitFor<string>(
            `(() => { const text = document.querySelector(${JSON.stringify(saveState)})?.textContent.trim() ?? "";
                return text.startsWith("Saved ") ? text : null; })()`,
            "the header to show a save",
            options,
        );
    }

    /** Waits until the header's save state shows nothing. */
    waitForNoSaveState(options: WaitOptions = {}): Promise<void> {
        return this.element.element(byTestId(saveStateId), "").waitForCount(1, options);
    }

    /** An item of the bottom bar. */
    barItem(item: BarItem): PageElement {
        return this.element.byTestId(`document-${item}`);
    }

    /** Waits until an item of the bottom bar shows the text. */
    waitForBarText(item: BarItem, text: string, options: WaitOptions = {}): Promise<void> {
        return this.element.element(byTestId(`document-${item}`), text).waitForCount(1, options);
    }

    /** Whether every shown item of the bottom bar ends within the bar, none is cut off at its end. */
    async barFits(): Promise<boolean> {
        const bar = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId("document-bar")}`;
        return this.owner.page.evaluate<boolean>(
            `(() => { const bar = document.querySelector(${JSON.stringify(bar)});
                const end = bar.getBoundingClientRect().right;
                return [...bar.querySelectorAll("[data-test-id]")].every((item) => item.getBoundingClientRect().right <= end + 0.5); })()`,
        );
    }

    /** Whether the bar item opens a menu, rather than only showing its value. */
    async barItemHasMenu(item: BarItem): Promise<boolean> {
        return this.barItem(item).hasAttribute("popovertarget");
    }

    /** Switches every line to the ending through the bar's menu. */
    async chooseLineEnding(lineEnding: "lf" | "crlf", options: WaitOptions = {}): Promise<void> {
        await this.barItem("line-ending").click(options);
        await this.element.byTestId(`document-line-ending-${lineEnding}`).click(options);
    }

    /** In Raw text gives new lines the ending through the bar's menu. */
    async chooseNewLineEnding(lineEnding: "lf" | "crlf" | "cr", options: WaitOptions = {}): Promise<void> {
        await this.barItem("new-line-ending").click(options);
        await this.element.byTestId(`document-new-line-ending-${lineEnding}`).click(options);
    }

    /** Waits until the Raw text menu of the ending for new lines has the ending checked. */
    waitForNewLineEnding(lineEnding: "lf" | "crlf" | "cr", options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-new-line-ending-${lineEnding}`).waitForAttribute("aria-pressed", "true", options);
    }

    /** Makes saves write a byte order mark, or none, through the bar's menu. */
    async chooseEncoding(byteOrderMark: boolean, options: WaitOptions = {}): Promise<void> {
        await this.barItem("encoding").click(options);
        await this.element.byTestId(byteOrderMark ? "document-encoding-utf8-bom" : "document-encoding-utf8").click(options);
    }

    /** Shows the text in a language through the bar's menu, by the language's Monaco id. */
    async chooseLanguage(id: string, options: WaitOptions = {}): Promise<void> {
        await this.barItem("language").click(options);
        await this.element.byTestId(`document-language-${id}`).click(options);
    }

    /** Opens the menu of an item a narrow bar folded away through the bar's overflow menu. */
    async openFolded(item: FoldableItem, options: WaitOptions = {}): Promise<void> {
        await this.barItem("bar-overflow").click(options);
        await this.element.byTestId(`document-${item}-folded`).click(options);
    }

    /** Waits until the open menu with the test id sits right above or below the bar item, overlapping it sideways. */
    async waitForMenuAt(menu: string, item: BarItem, options: WaitOptions = {}): Promise<void> {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        const popover = `${editor} ${byTestId(menu)}:popover-open`;
        const anchor = `${editor} ${byTestId(`document-${item}`)}`;
        await this.owner.page.waitFor<boolean>(
            `(() => { const menu = document.querySelector(${JSON.stringify(popover)})?.getBoundingClientRect();
                const button = document.querySelector(${JSON.stringify(anchor)})?.getBoundingClientRect();
                if (!menu || !button || button.width === 0) return null;
                const beside = menu.left < button.right && menu.right > button.left;
                const touching = Math.abs(menu.bottom - button.top) < 12 || Math.abs(menu.top - button.bottom) < 12;
                return beside && touching ? true : null; })()`,
            `${menu} to open next to the ${item} item`,
            options,
        );
    }

    /** Gives the focus to an item of the bottom bar. */
    async focusBarItem(item: BarItem): Promise<void> {
        const selector = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(`document-${item}`)}`;
        await this.owner.page.evaluate(`document.querySelector(${JSON.stringify(selector)}).focus()`);
    }

    /** Waits until the bar's menu with the test id is open, or closed. */
    waitForBarMenu(menu: string, open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.element(`${byTestId(menu)}:popover-open`).waitForCount(open ? 1 : 0, options);
    }

    /** Waits until the element with the test id in the document's view has the focus. */
    async waitForFocusOn(testId: string, options: WaitOptions = {}): Promise<void> {
        const selector = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(testId)}`;
        await this.owner.page.waitFor<boolean>(
            `document.activeElement === document.querySelector(${JSON.stringify(selector)}) ? true : null`,
            `the focus on ${testId}`,
            options,
        );
    }

    /** Presses Tab until the element with the test id in the document's view has the focus, at most that often. */
    async tabTo(testId: string, atMost = 10): Promise<void> {
        const selector = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} ${byTestId(testId)}`;
        const focused = () =>
            this.owner.page.evaluate<boolean>(`document.activeElement?.matches(${JSON.stringify(selector)}) ?? false`);
        for (let presses = 0; presses < atMost && !(await focused()); ++presses) {
            await this.owner.page.press("Tab");
            await this.owner.page.nextFrames();
        }
        if (!(await focused()))
            throw new Error(`${atMost} presses of Tab do not focus ${testId}`);
    }

    /** Sets the width of the document's view in its style, unlike a drag no click reaches the page. */
    async setViewWidth(width: number): Promise<void> {
        const editor = byTestId(documentEditorId, {[pathAttribute]: this.path});
        await this.owner.page.evaluate(`(() => { const view = document.querySelector(${JSON.stringify(editor)});
            view.style.width = "${width}px"; view.style.flex = "none"; })()`);
    }

    /** Opens the language menu and its list of all languages, whose filter takes the focus. */
    async openAllLanguages(options: WaitOptions = {}): Promise<void> {
        await this.barItem("language").click(options);
        await this.element.byTestId("document-language-more").click(options);
        await this.element.byTestId("document-language-filter").waitForCount(1, options);
    }

    /** Waits until the language menu is open, or closed. */
    waitForLanguageMenu(open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.element(`${byTestId("document-language-menu")}:popover-open`).waitForCount(open ? 1 : 0, options);
    }

    /** Waits until the language menu marks the language Enter takes and its hint names it. */
    async waitForEnterTarget(id: string, name: string, options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(`document-language-${id}`).waitForAttribute("data-enter-target", "true", options);
        await this.element.byTestId("document-language-hint").waitForMention([name], options);
    }

    /** The ids of the languages the open language menu lists. */
    listedLanguages(): Promise<string[]> {
        const choices = `${byTestId(documentEditorId, {[pathAttribute]: this.path})} .document-editor-language-choices > button:not([hidden])`;
        return this.owner.page.evaluate<string[]>(`[...document.querySelectorAll(${JSON.stringify(choices)})]
            .map((choice) => choice.getAttribute("data-test-id").slice("document-language-".length))`);
    }

    /** Waits until the language menu lists the language, or leaves it out. */
    waitForLanguageListed(id: string, listed: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(`document-language-${id}`).waitForAttribute("hidden", !listed, options);
    }

    /** Waits until Monaco shows the text in the language with this id. */
    waitForEditorLanguage(id: string, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(textId).waitForAttribute("data-mode-id", id, options);
    }

    /** The tooltip of the header's path. */
    async pathTooltip(): Promise<string | null> {
        return this.element.byTestId("document-path").attribute("title");
    }

    /** Waits until the tooltip of the header's path mentions every part. */
    async waitForPathTooltip(parts: string[], options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId("document-path").waitForAttributeMention("title", parts, options);
    }

    /** Starts noting whether the document's tab ever shows that it saves, for tabWasSaving. */
    async recordTabSaving(): Promise<void> {
        const tab = `${tabSelector}${byAttribute("title", this.caption)}`;
        await this.owner.page.evaluate(`(() => {
            const tab = document.querySelector(${JSON.stringify(tab)});
            globalThis.__tabWasSaving = false;
            globalThis.__tabSavingObserver = new MutationObserver(() => {
                if (tab.hasAttribute("${tabSavingAttribute}"))
                    globalThis.__tabWasSaving = true;
            });
            globalThis.__tabSavingObserver.observe(tab, {attributes: true});
        })()`);
    }

    /** Whether the tab showed that it saves since recordTabSaving, which stops noting it. */
    tabWasSaving(): Promise<boolean> {
        return this.owner.page.evaluate<boolean>(`(() => {
            globalThis.__tabSavingObserver?.disconnect();
            return globalThis.__tabWasSaving === true;
        })()`);
    }

    /** Waits until the tab shows that the document saves, or not. */
    waitForTabSaving(expected: boolean, options: WaitOptions = {}): Promise<void> {
        return this.tab().waitForAttribute(tabSavingAttribute, expected, options);
    }

    /** Clicks the bar's Find button. */
    find(options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(findId).click(options);
    }

    /** Waits until the Find button tells that the find widget is open, or closed. */
    waitForFind(open: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.byTestId(findId).waitForAttribute("aria-expanded", String(open), options);
    }
}

/** The keys of the mode strip's tabs. */
const modes = ["text", "raw", "hex"];

/** The bar items a narrow bar folds into its overflow menu. */
export const foldableItems = ["encoding", "language"] as const;
export type FoldableItem = (typeof foldableItems)[number];

const overflowMenuId = "document-bar-overflow-menu";
/** How much narrowUntilFolded narrows the view at a time and where it gives up, in pixels. */
const foldStep = 20;
const narrowestFold = 200;

/** The items of the bottom bar that tests read or use. */
export type BarItem =
    | "cursor"
    | "line-ending"
    | "new-line-ending"
    | "escaped"
    | "encoding"
    | "language"
    | "bar-overflow"
    | "hex-offset"
    | "hex-byte"
    | "hex-selection"
    | "hex-size"
    | "go-to-offset";

/** A mode of the mode strip. */
export type Mode = "text" | "raw" | "hex";

/** A column of the Hex view: the bytes as hex digits or as ASCII. */
export type HexPane = "bytes" | "ascii";

/** A row of the Hex view: its offset, its bytes as hex digits and as ASCII. */
export interface HexRow {
    offset: string;
    hex: string;
    ascii: string;
}

/** The document tab of a path, whether it is open or not. */
export function documentEditor(owner: PageOwner, path: string, caption: string = path): DocumentEditor {
    return new DocumentEditor(owner, path, caption);
}

/** The views of all open documents. */
export function documentEditors(owner: PageOwner): PageElement {
    return owner.page.element(byTestId(documentEditorId));
}
