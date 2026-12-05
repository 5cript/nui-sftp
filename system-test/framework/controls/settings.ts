// The settings overlay of an application.
import {byAttribute, byTestId} from "../page.ts";
import type {PageOwner, WaitOptions} from "../page.ts";

const overlayId = "settings";
const openButtonId = "open-settings";
const closeButtonId = "close-settings";
const openAttribute = "data-test-open";
const loadedAttribute = "data-test-loaded";
const groupHeaderId = "settings-group-header";
const collapsedAttribute = "data-test-collapsed";
/** The switch component renders this for a setting that is on or off, it is not part of the application's own code. */
const switchSelector = ".script-nui-switch";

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

    /**
     * Flips the switch of a setting that is on or off, in the section the open settings show. A collapsed group
     * around the setting is expanded first. The application saves the change, which the toolbar answers with a
     * load of the session configurations.
     *
     * @param settingId The id the frontend addresses the setting by, such as
     * "setting-general-general-userInterface-showHiddenFilesLocally".
     */
    async toggle(settingId: string, options: WaitOptions = {}): Promise<void> {
        const setting = byAttribute("id", settingId);
        // The content of a group follows its header.
        const collapsedHeader = this.owner.page.element(`${byTestId(groupHeaderId)}[${collapsedAttribute}]:has(+ * ${setting})`);
        if (await collapsedHeader.exists()) {
            await collapsedHeader.click(options);
            await collapsedHeader.waitForCount(0, options);
        }
        await this.owner.page.element(`${setting} ${switchSelector}`).click(options);
    }

    /** Whether the application shows the settings, as the frontend itself tracks it. */
    isOpen(): Promise<boolean> {
        return this.owner.page.byTestId(overlayId).hasAttribute(openAttribute);
    }
}
