// The settings overlay of an application.
import {byAttribute, byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

const overlayId = "settings";
const openButtonId = "open-settings";
const closeButtonId = "close-settings";
const openAttribute = "data-test-open";
const loadedAttribute = "data-test-loaded";
/** The session configuration whose values the page shows, empty while they load. */
const loadedSessionAttribute = "data-test-loaded-session";
const groupHeaderId = "settings-group-header";
const collapsedAttribute = "data-test-collapsed";
/** One per section in the side panel of the settings, those of the session configurations carry their name. */
const sectionId = "settings-section";
/** What the section with the option groups is called in the side panel. */
const inheritableSectionText = "Inheritable Settings";
const generalSectionText = "General Settings";
/** The notices the proxy settings show, their data-test-style the style of the strip. */
const proxyNoticeId = "proxy-notice";
const deleteSessionButtonId = "delete-session";
/** The notice a setting shows about its value, its data-test-style the style of the strip. */
const noticeId = "setting-notice";
/** The picture of the dock that picks where new documents open, its tabs, tab areas and zones carry test attributes. */
const placementId = "document-placement";
const placementSettingId = "setting-general-general-editor-documentPlacement";
const placementSentenceId = "document-placement-sentence";
/** What the reset button of every setting says as its alt text. */
const resetAlternativeText = "Reset to default value";
/** The dialog component gives its Ok button this id, it is not part of the application's own code. */
const dialogOkButtonSelector = 'dialog[open] [id$="_ok"]';
/** The switch component renders this for a setting that is on or off, it is not part of the application's own code. */
const switchSelector = ".script-nui-switch";
/** The select component renders this button and a popover with an element per option, not the application's own code. */
const selectSelector = ".script-nui-select";
const selectOptionSelector = ".script-nui-select-popover div[data-index]";
/** The tag box component renders these, the application's own code does not. */
const tagInputSelector = ".script-nui-tag-box-input";
const tagBoxSelector = ".script-nui-tag-box";
const tagSelector = ".script-nui-tag-box .script-nui-pill-label";

export interface ProxyNoticeOptions extends WaitOptions {
    /** Only notices in this style. */
    style?: "danger";
}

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

    /** The text of a setting: its name and its help. Expands the group around the setting like toggle(). */
    async textOf(settingId: string, options: WaitOptions = {}): Promise<string> {
        const setting = await this.expandGroupOf(settingId, options);
        return (await this.owner.page.element(setting).texts())[0] ?? "";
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

    /**
     * Picks where new documents open on the picture of the dock: clicks the tab of the anchor, then the zone of the
     * action in its tab area, which saves it. Anchor and action are the names the configuration uses: "FileTracking",
     * "SplitBelow".
     */
    async placeDocuments(anchor: string, action: string, options: WaitOptions = {}): Promise<void> {
        await this.expandGroupOf(placementSettingId, options);
        const picker = this.owner.page.byTestId(placementId);
        await picker.element(byAttribute("data-test-tab", anchor)).click(options);
        await picker.element(`${byAttribute("data-test-anchor", anchor)} ${byAttribute("data-test-action", action)}`).click(options);
    }

    /** Presses the reset button of a setting, which saves its default. Expands the group around it like toggle(). */
    async reset(settingId: string, options: WaitOptions = {}): Promise<void> {
        const setting = await this.expandGroupOf(settingId, options);
        await this.owner.page.element(`${setting} ${byAttribute("alt", resetAlternativeText)}`).click(options);
    }

    /** The anchors the tab areas of the picture of the dock aim at. */
    placementAnchors(): Promise<Array<string | null>> {
        return this.owner.page.byTestId(placementId).element("[data-test-anchor]").attributes("data-test-anchor");
    }

    /** The zone of the picture that is chosen: its tab area's anchor and its action, null for none. */
    chosenPlacementZone(): Promise<{anchor: string; action: string} | null> {
        const zone = JSON.stringify(`${byTestId(placementId)} .document-placement-zone.chosen`);
        return this.owner.page.evaluate(`(() => {
            const zone = document.querySelector(${zone});
            return zone === null ? null : {
                anchor: zone.closest("[data-test-anchor]").getAttribute("data-test-anchor"),
                action: zone.getAttribute("data-test-action"),
            };
        })()`);
    }

    /** The placement of new documents in words, as the settings show it. */
    async placementText(): Promise<string> {
        const [text] = await this.owner.page.byTestId(placementSentenceId).texts();
        return text ?? "";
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

    /** Shows the section with the option groups that sessions inherit from. */
    async showInheritable(options: WaitOptions = {}): Promise<void> {
        await this.owner.page.element(byTestId(sectionId), inheritableSectionText).click(options);
    }

    /** Shows the section with the general settings, in English. */
    async showGeneral(options: WaitOptions = {}): Promise<void> {
        await this.owner.page.element(byTestId(sectionId), generalSectionText).click(options);
    }

    /** Shows the section of a session configuration and resolves once it shows the values of that one. */
    async showSession(name: string, options: WaitOptions = {}): Promise<void> {
        await this.owner.page.byTestId(sectionId, {session: name}).click(options);
        await this.owner.page.byTestId(overlayId).waitForAttribute(loadedSessionAttribute, name, options);
    }

    /** Adds a tag to a setting that is a list of tags, which saves it. Expands the group around it like toggle(). */
    async addTag(settingId: string, tag: string, options: WaitOptions = {}): Promise<void> {
        const setting = await this.expandGroupOf(settingId, options);
        await this.owner.page.element(`${setting} ${tagInputSelector}`).click(options);
        await this.owner.page.insertText(tag);
        await this.owner.page.press("Enter");
    }

    /** The tags a setting shows, also those it inherits. */
    tags(settingId: string): Promise<string[]> {
        return this.owner.page.element(`${byAttribute("id", settingId)} ${tagSelector}`).texts();
    }

    /** Whether the tags of a setting can be edited, which those it inherits cannot. */
    async tagsAreEditable(settingId: string): Promise<boolean> {
        const tags = this.owner.page.element(`${byAttribute("id", settingId)} ${tagBoxSelector}`);
        return !(await tags.hasAttribute("inert"));
    }

    /** What the empty field of a setting asks for. */
    fieldPlaceholder(settingId: string): Promise<string> {
        const field = JSON.stringify(`${byAttribute("id", settingId)} input:not([type="checkbox"])`);
        return this.owner.page.evaluate(`document.querySelector(${field}).placeholder`);
    }

    /** What the field of a setting shows, also when it inherits the value. */
    fieldText(settingId: string): Promise<string> {
        const field = JSON.stringify(`${byAttribute("id", settingId)} input`);
        return this.owner.page.evaluate(`document.querySelector(${field}).value`);
    }

    /** Whether the switch and the field of a setting can be used. */
    async usable(settingId: string, options: WaitOptions = {}): Promise<{switch: boolean; field: boolean}> {
        const setting = await this.expandGroupOf(settingId, options);
        const row = JSON.stringify(setting);
        return this.owner.page.evaluate(`(() => {
            const row = document.querySelector(${row});
            return {
                switch: !row.querySelector(${JSON.stringify(switchSelector)}).disabled,
                field: !row.querySelector("input").disabled,
            };
        })()`);
    }

    /** The notice right below a setting, null without one. */
    async noticeBelow(settingId: string, options: WaitOptions = {}): Promise<string | null> {
        const setting = await this.expandGroupOf(settingId, options);
        const [text] = await this.owner.page.element(`${setting} + * ${byTestId(noticeId)}`).texts();
        return text ?? null;
    }

    /** The option the select of a setting shows, also when it inherits the value. */
    choice(settingId: string): Promise<string> {
        const select = JSON.stringify(`${byAttribute("id", settingId)} ${selectSelector}`);
        return this.owner.page.evaluate(`(() => {
            const select = document.querySelector(${select}).cloneNode(true);
            for (const options of select.querySelectorAll("[popover]"))
                options.remove();
            return select.textContent.trim();
        })()`);
    }

    /** Whether the setting has a row in its expanded group, not hidden by another setting. */
    async isShown(settingId: string, options: WaitOptions = {}): Promise<boolean> {
        const setting = await this.expandGroupOf(settingId, options);
        const row = JSON.stringify(`${setting} > *`);
        return this.owner.page.evaluate(`document.querySelector(${row}).checkVisibility()`);
    }

    /** Waits until the proxy settings of the shown section have a notice that mentions every part and resolves its text. */
    async proxyNotice(settingId: string, parts: string[], options: ProxyNoticeOptions = {}): Promise<string> {
        return (await this.proxyNotices(settingId, options)).waitForMention(parts, options);
    }

    /** Waits until the proxy settings of the shown section have no notice, or none in the style. */
    async waitForNoProxyNotice(settingId: string, options: ProxyNoticeOptions = {}): Promise<void> {
        await (await this.proxyNotices(settingId, options)).waitForCount(0, options);
    }

    private async proxyNotices(settingId: string, options: ProxyNoticeOptions): Promise<PageElement> {
        const setting = await this.expandGroupOf(settingId, options);
        const attributes: Record<string, string> = options.style === undefined ? {} : {style: options.style};
        return this.owner.page.element(`${setting} + * ${byTestId(proxyNoticeId, attributes)}`);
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
