// The named groups of one kind of options, such as the SSH options, in the inheritable settings.
import {byAttribute, byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";
import {ConfirmDialog} from "./confirm_dialog.ts";

const groupHeaderId = "settings-group-header";
const collapsedAttribute = "data-test-collapsed";
const selectId = "option-group-select";
const addButtonId = "add-option-group";
const removeButtonId = "remove-option-group";
/** The select component renders an element per option in a popover, it is not part of the application's own code. */
const optionSelector = "[popover] div[data-index]";
/** What asks for the name of a new group. */
const nameInputSelector = `dialog[open] ${byTestId("input-dialog-input")}`;

export class OptionGroups {
    private readonly owner: PageOwner;
    private readonly container: PageElement;

    /** @param settingId The id of any setting of the kind in the inheritable settings, which have to be shown. */
    constructor(owner: PageOwner, settingId: string) {
        this.owner = owner;
        this.container = owner.page.element(`.settings-group:has(${byAttribute("id", settingId)})`);
    }

    /** Selects a group, the page shows its values then. */
    async select(name: string, options: WaitOptions = {}): Promise<void> {
        await this.expand(options);
        await this.container.byTestId(selectId).click(options);
        await this.container.byTestId(selectId).element(optionSelector, name).click(options);
    }

    /** Adds a group with the values the page shows. The name of a group that is there already asks a question. */
    async add(name: string, options: WaitOptions = {}): Promise<void> {
        await this.expand(options);
        await this.container.byTestId(addButtonId).click(options);
        await this.owner.page.element(nameInputSelector).click(options);
        await this.owner.page.insertText(name);
        await this.owner.page.press("Enter");
        await this.owner.page.element(nameInputSelector).waitForCount(0, options);
    }

    /** Removes the selected group and confirms it. */
    async removeSelected(options: WaitOptions = {}): Promise<void> {
        await this.expand(options);
        await this.container.byTestId(removeButtonId).click(options);
        await new ConfirmDialog(this.owner).press("ok", options);
    }

    private async expand(options: WaitOptions): Promise<void> {
        const collapsedHeader = this.container.element(`${byTestId(groupHeaderId)}[${collapsedAttribute}]`);
        if (await collapsedHeader.exists()) {
            await collapsedHeader.click(options);
            await collapsedHeader.waitForCount(0, options);
        }
    }
}
