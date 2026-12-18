// The layouts of an application, as the layout select of the toolbar offers them: the saved layouts of the type of
// the selected session configuration and the default layout.
import {byAttribute, byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

/** The name of the layout that is always there, the one of a session without a saved layout. */
export const defaultLayout = "---";

/** A tab area of the dock: where it is in the page and the labels of its tabs. */
export interface DockTabArea {
    left: number;
    top: number;
    labels: string[];
}

/** The tab areas of the dock the page shows, hidden ones left out. */
export function dockTabAreas(owner: PageOwner): Promise<DockTabArea[]> {
    return owner.page.evaluate(`[...document.querySelectorAll(".lm-DockPanel-tabBar")]
        .map((bar) => ({bar, box: bar.getBoundingClientRect()}))
        .filter(({box}) => box.width > 0)
        .map(({bar, box}) => ({
            left: box.left,
            top: box.top,
            labels: [...bar.querySelectorAll(".lm-TabBar-tabLabel")].map((node) => node.textContent),
        }))`);
}

/** The tab area of the dock with the tab labelled so, undefined when none has it. */
export async function dockTabArea(owner: PageOwner, label: string): Promise<DockTabArea | undefined> {
    return (await dockTabAreas(owner)).find((area) => area.labels.includes(label));
}

const layoutSelectId = "layout-select";
const saveLayoutButtonId = "save-layout";
/** The input of the dialog that asks for the layout's name, rendered by the text input component. */
const nameInputSelector = "dialog[open] input";
/** Empty until the toolbar loaded the layouts for the first time. */
const selectedAttribute = "data-test-selected";
/** The name of the layout, on what the select shows for each of its options. */
const layoutAttribute = "data-test-layout";

export class Layouts {
    private readonly owner: PageOwner;

    constructor(owner: PageOwner) {
        this.owner = owner;
    }

    /** The names of all layouts the toolbar offers, the default layout first. */
    async list(options: WaitOptions = {}): Promise<string[]> {
        await this.waitUntilLoaded(options);
        const names = await this.layoutSelect().element(`[${layoutAttribute}]`).attributes(layoutAttribute);
        return names.map((name) => name ?? "");
    }

    /** The name of the selected layout. */
    async selected(options: WaitOptions = {}): Promise<string> {
        await this.waitUntilLoaded(options);
        return (await this.layoutSelect().attribute(selectedAttribute, options)) ?? "";
    }

    /** Selects a layout in the toolbar. */
    async select(name: string, options: WaitOptions = {}): Promise<void> {
        await this.waitUntilLoaded(options);
        await this.layoutSelect().click(options);
        await this.layoutSelect().element(byAttribute(layoutAttribute, name)).click(options);
        await this.layoutSelect().waitForAttribute(selectedAttribute, name, options);
    }

    /**
     * Saves the layout of the shown session under a new name, with the button of the toolbar and the name typed into
     * its dialog, over the name it suggests. Resolves once the toolbar selected it, which it does after the layout was
     * written. A name in use is refused: the toolbar would ask to overwrite it.
     */
    async save(name: string, options: WaitOptions = {}): Promise<void> {
        if ((await this.list(options)).includes(name))
            throw new Error(`a layout named "${name}" exists, save() only makes new ones`);
        await this.owner.page.byTestId(saveLayoutButtonId).click(options);
        await this.owner.page.element(nameInputSelector).click(options);
        await this.owner.page.press("Control+A");
        await this.owner.page.insertText(name);
        await this.owner.page.press("Enter");
        await this.layoutSelect().waitForAttribute(selectedAttribute, name, options);
    }

    private layoutSelect(): PageElement {
        return this.owner.page.byTestId(layoutSelectId);
    }

    /** The toolbar loads the layouts together with the session configurations. */
    private async waitUntilLoaded(options: WaitOptions): Promise<void> {
        const selected = `document.querySelector(${JSON.stringify(byTestId(layoutSelectId))}).getAttribute("${selectedAttribute}")`;
        await this.owner.page.waitFor(selected, "the layouts of the toolbar", options);
    }
}
