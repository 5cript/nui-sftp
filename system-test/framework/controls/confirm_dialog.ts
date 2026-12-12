// The application's confirm dialog: one at a time, its footer buttons named by the ids the dialog gives them.
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

const openDialogSelector = "dialog[open]";

/** The buttons a confirm can show. Some confirms relabel them: the unsaved confirm's Save and Discard are Yes and No. */
export type ConfirmButton = "ok" | "yes" | "no" | "cancel";

export class ConfirmDialog {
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

    /** The dialog's text: header, body and button labels. */
    async text(): Promise<string> {
        return (await this.element.texts())[0] ?? "";
    }

    /** Presses a button and waits until the dialog is gone. */
    async press(button: ConfirmButton, options: WaitOptions = {}): Promise<void> {
        await this.owner.page.element(`${openDialogSelector} [id$="_${button}"]`).click(options);
        await this.waitUntilClosed(options);
    }
}

/** The confirm dialog of the page, open or not. */
export function confirmDialog(owner: PageOwner): ConfirmDialog {
    return new ConfirmDialog(owner);
}
