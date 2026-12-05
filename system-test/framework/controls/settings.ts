// The settings overlay of an application.
import type {PageOwner, WaitOptions} from "../page.ts";

const overlayId = "settings";
const openButtonId = "open-settings";
const closeButtonId = "close-settings";
const openAttribute = "data-test-open";
const loadedAttribute = "data-test-loaded";

export class Settings {
    private readonly owner: PageOwner;

    constructor(owner: PageOwner) {
        this.owner = owner;
    }

    /** Opens the settings with the button of the toolbar and resolves once they are loaded. */
    async open(options: WaitOptions = {}): Promise<void> {
        await this.owner.page.byTestId(openButtonId).click(options);
        await this.owner.page.byTestId(overlayId).waitForAttribute(openAttribute, true, options);
        await this.owner.page.byTestId(overlayId).waitForAttribute(loadedAttribute, true, options);
    }

    /** Closes the settings with their close button. */
    async close(options: WaitOptions = {}): Promise<void> {
        await this.owner.page.byTestId(closeButtonId).click(options);
        await this.owner.page.byTestId(overlayId).waitForAttribute(openAttribute, false, options);
    }

    /** Whether the application shows the settings, as the frontend itself tracks it. */
    isOpen(): Promise<boolean> {
        return this.owner.page.byTestId(overlayId).hasAttribute(openAttribute);
    }
}
