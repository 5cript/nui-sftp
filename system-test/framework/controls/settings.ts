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
/** One per section in the side panel of the settings, those of the session configurations carry their name. */
const sectionId = "settings-section";
const deleteSessionButtonId = "delete-session";
/** The notice a setting shows about its value, its data-test-style the style of the strip. */
const noticeId = "setting-notice";
/** The dialog component gives its Ok button this id, it is not part of the application's own code. */
const dialogOkButtonSelector = 'dialog[open] [id$="_ok"]';
/** The switch component renders this for a setting that is on or off, it is not part of the application's own code. */
const switchSelector = ".script-nui-switch";
/** The select component renders this button and a popover with an element per option, not the application's own code. */
const selectSelector = ".script-nui-select";
const selectOptionSelector = ".script-nui-select-popover div[data-index]";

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
        const setting = await this.expandGroupOf(settingId, options);
        await this.owner.page.element(`${setting} ${switchSelector}`).click(options);
    }

    /**
     * Types a value into the field of a setting over what it holds and leaves the field with Tab, which saves it.
     * Expands the group around the setting like toggle().
     */
    async enter(settingId: string, value: string, options: WaitOptions = {}): Promise<void> {
        const setting = await this.expandGroupOf(settingId, options);
        await this.owner.page.element(`${setting} input`).click(options);
        await this.owner.page.press("Control+A");
        await this.owner.page.insertText(value);
        await this.owner.page.press("Tab");
    }

    /**
     * Chooses an option of a setting with a select, by the text the option shows, which saves it. Expands the group
     * around the setting like toggle().
     */
    async choose(settingId: string, optionText: string, options: WaitOptions = {}): Promise<void> {
        const setting = await this.expandGroupOf(settingId, options);
        await this.owner.page.element(`${setting} ${selectSelector}`).click(options);
        await this.owner.page.element(`${setting} ${selectOptionSelector}`, optionText).click(options);
    }

    /** Waits until the settings show a notice in the style, "warning" or "danger", or none for null. */
    async waitForNotice(style: "warning" | "danger" | null, options: WaitOptions = {}): Promise<void> {
        if (style === null) {
            await this.owner.page.byTestId(noticeId).waitForCount(0, options);
            return;
        }
        await this.owner.page.byTestId(noticeId, {style}).waitForCount(1, options);
    }

    /** The text of the notice the settings show. */
    async noticeText(): Promise<string> {
        const [text] = await this.owner.page.byTestId(noticeId).texts();
        return text ?? "";
    }

    /** Expands a collapsed group around the setting and resolves the setting's selector. */
    private async expandGroupOf(settingId: string, options: WaitOptions): Promise<string> {
        const setting = byAttribute("id", settingId);
        // The content of a group follows its header.
        const collapsedHeader = this.owner.page.element(`${byTestId(groupHeaderId)}[${collapsedAttribute}]:has(+ * ${setting})`);
        if (await collapsedHeader.exists()) {
            await collapsedHeader.click(options);
            await collapsedHeader.waitForCount(0, options);
        }
        return setting;
    }

    /**
     * Deletes a session configuration in the open settings: shows its section, presses its delete button and
     * confirms. Resolves once the settings no longer list it. The application saves the change, which the toolbar
     * answers with a load of the session configurations.
     */
    async deleteSession(name: string, options: WaitOptions = {}): Promise<void> {
        const section = this.owner.page.byTestId(sectionId, {session: name});
        await section.click(options);
        await this.owner.page.byTestId(deleteSessionButtonId).click(options);
        await this.owner.page.element(dialogOkButtonSelector).click(options);
        await section.waitForCount(0, options);
    }

    /** Whether the application shows the settings, as the frontend itself tracks it. */
    isOpen(): Promise<boolean> {
        return this.owner.page.byTestId(overlayId).hasAttribute(openAttribute);
    }
}
