// The session configurations of an application: the servers and local shells of the settings, as the server select
// of the toolbar offers them.
import {byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";

const toolbarId = "toolbar";
const serverSelectId = "server-select";
/** Counts how often the toolbar loaded the session configurations. */
const loadsAttribute = "data-test-server-loads";
const selectedAttribute = "data-test-selected";
/** The select component renders one of these per option, it is not part of the application's own code. */
const optionSelector = "[popover] > div[data-index]";

export class SessionConfigurations {
    private readonly owner: PageOwner;

    constructor(owner: PageOwner) {
        this.owner = owner;
    }

    /** The names of all session configurations, in the order of the toolbar. */
    async list(options: WaitOptions = {}): Promise<string[]> {
        await this.waitUntilLoaded(options);
        return this.serverSelect().element(optionSelector).texts();
    }

    /** The name of the selected session configuration, "" when there is none. */
    async selected(options: WaitOptions = {}): Promise<string> {
        await this.waitUntilLoaded(options);
        return (await this.serverSelect().attribute(selectedAttribute, options)) ?? "";
    }

    /** Selects a session configuration in the toolbar. */
    async select(name: string, options: WaitOptions = {}): Promise<void> {
        await this.waitUntilLoaded(options);
        await this.serverSelect().click(options);
        await this.serverSelect().element(optionSelector, name).click(options);
        await this.serverSelect().waitForAttribute(selectedAttribute, name, options);
    }

    /**
     * How often the toolbar loaded the session configurations: once after the start and once more after every
     * change of the settings. What changes the settings reads it before and waits for the next load after:
     *
     *   const loads = await sessionConfigurations.loads();
     *   // change the settings
     *   await sessionConfigurations.waitForLoads(loads + 1);
     */
    async loads(options: WaitOptions = {}): Promise<number> {
        return Number(await this.owner.page.byTestId(toolbarId).attribute(loadsAttribute, options));
    }

    /** Waits until the toolbar loaded the session configurations at least that often. */
    async waitForLoads(count: number, options: WaitOptions = {}): Promise<void> {
        const loads = `Number(document.querySelector(${JSON.stringify(byTestId(toolbarId))}).getAttribute("${loadsAttribute}"))`;
        await this.owner.page.waitFor(`${loads} >= ${count}`, `load ${count} of the session configurations`, options);
    }

    private serverSelect(): PageElement {
        return this.owner.page.byTestId(serverSelectId);
    }

    /** Before its first load the toolbar has no session configurations. */
    private waitUntilLoaded(options: WaitOptions): Promise<void> {
        return this.waitForLoads(1, options);
    }
}
