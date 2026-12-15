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

    /**
     * Presses a button and waits until the dialog is gone, or asks something else: a way out that asks about several
     * documents asks the next one at once.
     */
    async press(button: ConfirmButton, options: WaitOptions = {}): Promise<void> {
        const buttonSelector = `${openDialogSelector} [id$="_${button}"]`;
        // The dialog with the button, not another open one such as the dialog of a lost connection.
        const asked = `document.querySelector(${JSON.stringify(buttonSelector)})?.closest("dialog")?.textContent`;
        const before = await this.owner.page.evaluate<string | null>(asked);
        await this.owner.page.element(buttonSelector).click(options);
        await this.owner.page.waitFor(
            `(${asked} ?? null) !== ${JSON.stringify(before)}`,
            `the dialog to close or ask something else after ${button}`,
            options,
        );
    }
}

/** The confirm dialog of the page, open or not. */
export function confirmDialog(owner: PageOwner): ConfirmDialog {
    return new ConfirmDialog(owner);
}
