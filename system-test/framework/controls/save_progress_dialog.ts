// The dialog the window's close shows while it waits for saves, one row per saving document.
import {byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

const openDialogSelector = `dialog[open]:has(${byTestId("save-progress")})`;

/** A document the dialog lists. */
export interface SavingDocument {
    name: string;
    /** Bytes its upload sent so far. */
    sent: number;
    done: boolean;
}

export class SaveProgressDialog {
    readonly owner: PageOwner;
    readonly element: PageElement;

    constructor(owner: PageOwner) {
        this.owner = owner;
        this.element = owner.page.element(openDialogSelector);
    }

    async waitUntilOpen(options: WaitOptions = {}): Promise<void> {
        await this.element.waitForCount(1, options);
    }

    async waitUntilClosed(options: WaitOptions = {}): Promise<void> {
        await this.element.waitForCount(0, options);
    }

    /** The documents it lists, in order. */
    async documents(): Promise<SavingDocument[]> {
        return this.owner.page.evaluate<SavingDocument[]>(`Array.from(document.querySelectorAll(${JSON.stringify(
            `${openDialogSelector} ${byTestId("saving-document")}`,
        )})).map((row) => ({
            name: row.getAttribute("data-test-name"),
            sent: Number(row.getAttribute("data-test-sent")),
            done: row.hasAttribute("data-test-done"),
        }))`);
    }

    /** Waits until the upload of the document @p name sent more than @p bytes. */
    async waitForSentPast(name: string, bytes: number, options: WaitOptions = {}): Promise<void> {
        const row = `${openDialogSelector} ${byTestId("saving-document", {name})}`;
        await this.owner.page.waitFor(
            `Number(document.querySelector(${JSON.stringify(row)})?.getAttribute("data-test-sent") ?? 0) > ${bytes}`,
            `the save of ${name} to send more than ${bytes} bytes`,
            options,
        );
    }

    /** Waits until it no longer says that the running operations are being aborted. */
    async waitUntilAbortDone(options: WaitOptions = {}): Promise<void> {
        const dialog = `${openDialogSelector} ${byTestId("save-progress")}`;
        await this.owner.page.waitFor(
            `!(document.querySelector(${JSON.stringify(dialog)})?.hasAttribute("data-test-aborting") ?? false)`,
            "the operations to be aborted",
            options,
        );
    }

    /** How often it drew the eye to itself, as the value that changes each time: null before the first. */
    async attention(): Promise<string | null> {
        return this.owner.page.element(`${openDialogSelector} ${byTestId("save-progress")}`).attribute("data-test-attention");
    }

    /** Presses Quit Without Waiting, which asks first: the dialog stays below the question. */
    async quitWithoutWaiting(options: WaitOptions = {}): Promise<void> {
        await this.button("yes").click(options);
    }

    /** Presses Keep a Local Copy and Quit, offered when every save goes to a server. */
    async keepLocalCopyAndQuit(options: WaitOptions = {}): Promise<void> {
        await this.button("no").click(options);
    }

    /** Whether it offers Keep a Local Copy and Quit. */
    async offersLocalCopy(): Promise<boolean> {
        return this.button("no").exists();
    }

    /** Presses Back to the App and waits for the dialog to go. */
    async backToTheApp(options: WaitOptions = {}): Promise<void> {
        await this.button("cancel").click(options);
        await this.waitUntilClosed(options);
    }

    private button(name: "yes" | "no" | "cancel"): PageElement {
        return this.owner.page.element(`${openDialogSelector} [id$="_${name}"]`);
    }
}

/** The save progress dialog of the page, open or not. */
export function saveProgressDialog(owner: PageOwner): SaveProgressDialog {
    return new SaveProgressDialog(owner);
}
