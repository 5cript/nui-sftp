// The application's confirm dialog: one at a time, its footer buttons named by the ids the dialog gives them.
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

/** The dialog counts its questions: the next one can have the same text. */
const questionAttribute = "data-test-question";
/** Not another open dialog, such as the one of a lost connection. */
const openDialogSelector = `dialog[open]:has([${questionAttribute}])`;
/** The question of the open dialog in the page, null without one. */
const questionExpression = `(document.querySelector(${JSON.stringify(`${openDialogSelector} [${questionAttribute}]`)})
    ?.getAttribute("${questionAttribute}") ?? null)`;

/** The buttons a confirm can show. Some confirms relabel them: the unsaved confirm's Save and Discard are Yes and No. */
export type ConfirmButton = "ok" | "yes" | "no" | "all" | "none" | "cancel";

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

    /** Which question the open dialog asks, null without one: another question has another value, also with the same text. */
    async question(): Promise<string | null> {
        return this.owner.page.evaluate<string | null>(questionExpression);
    }

    /** Changes each time a close request draws the eye to the open dialog: null before the first. */
    async attention(): Promise<string | null> {
        return this.owner.page.evaluate<string | null>(`(document.querySelector(${JSON.stringify(
            `${openDialogSelector} [${questionAttribute}]`,
        )})?.getAttribute("data-test-attention") ?? null)`);
    }

    /** A button of the open dialog. */
    button(button: ConfirmButton): PageElement {
        return this.owner.page.element(buttonSelectorOf(button));
    }

    /** Waits until the button has the focus: the dialog gives it to the answer it suggests. */
    async waitForFocus(button: ConfirmButton, options: WaitOptions = {}): Promise<void> {
        await this.owner.page.waitFor(
            `document.querySelector(${JSON.stringify(buttonSelectorOf(button))})?.contains(document.activeElement)`,
            `the focus on ${button}`,
            options,
        );
    }

    /**
     * Presses a button once the dialog shows it and waits until the dialog is gone, or asks the next question: a way
     * out that asks about several documents asks the next one at once, about the same document again too.
     */
    async press(button: ConfirmButton, options: WaitOptions = {}): Promise<void> {
        await this.button(button).waitForCount(1, options);
        const before = await this.question();
        await this.button(button).click(options);
        await this.owner.page.waitFor(
            `${questionExpression} !== ${JSON.stringify(before)}`,
            `the dialog to close or ask something else after ${button}`,
            options,
        );
    }

    /** Holds a key until the dialog is gone: a short press does not close one that came up over a terminal or an editor. */
    async holdToClose(key: "Enter" | "Space" | "Escape"): Promise<void> {
        await this.owner.page.hold(key, () => this.waitUntilClosed());
    }

    /** Holds a key until the dialog is gone or asks the next question, see press(). */
    async holdToAnswer(key: "Enter" | "Space" | "Escape"): Promise<void> {
        const before = await this.question();
        await this.owner.page.hold(key, () => this.owner.page.waitFor(
            `${questionExpression} !== ${JSON.stringify(before)}`,
            `the dialog to close or ask something else while ${key} is held`,
        ).then(() => undefined));
    }

    /** Presses a key like a user who types: it goes down, repeats once and comes up. The dialog has to stay. */
    async staysAfterShort(key: "Enter" | "Space" | "Escape"): Promise<boolean> {
        const before = await this.question();
        await this.owner.page.hold(key, async () => {});
        await this.owner.page.nextFrames();
        return before !== null && await this.question() === before;
    }

    /** Gives a button the focus. */
    async focus(button: ConfirmButton): Promise<void> {
        await this.owner.page.evaluate(`document.querySelector(${JSON.stringify(buttonSelectorOf(button))}).focus()`);
        await this.waitForFocus(button);
    }

    /** Presses a button once the dialog shows it, without waiting for the dialog: for an answer that ends the application. */
    async pressWithoutWaiting(button: ConfirmButton, options: WaitOptions = {}): Promise<void> {
        await this.button(button).waitForCount(1, options);
        await this.button(button).click(options);
    }

    /**
     * Presses a button and clicks `next` in the same task of the page: nothing the answer starts, such as the
     * shutdown of a session, gets on before the second click.
     */
    async pressTogetherWith(button: ConfirmButton, next: PageElement, options: WaitOptions = {}): Promise<void> {
        await this.button(button).waitForCount(1, options);
        await this.button(button).clickTogetherWith(next);
    }
}

function buttonSelectorOf(button: ConfirmButton): string {
    return `${openDialogSelector} [id$="_${button}"]`;
}

/** The confirm dialog of the page, open or not. */
export function confirmDialog(owner: PageOwner): ConfirmDialog {
    return new ConfirmDialog(owner);
}
