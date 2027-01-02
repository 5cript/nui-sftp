import assert from "node:assert/strict";
import {byTestId, Fixture, skipOnboarding, Suite} from "../framework/index.ts";
import type {Page, PageElement} from "../framework/index.ts";

const aboutTab = "About";
const licensesTab = "Licenses";
const tabSelector = ".licenses-page-tab-item .lm-TabBar-tabLabel";
const shownTabSelector = ".licenses-page-tab-item .lm-mod-current .lm-TabBar-tabLabel";
const wanted = "nlohmann";

/** One application that shows its licenses. */
class OpenLicenses extends Fixture {
    page!: Page;
    licenses!: PageElement;

    override async setup(): Promise<void> {
        const application = await this.startApplication({home: await this.createConfiguredHome(skipOnboarding)});
        this.page = application.page;
        this.licenses = this.page.byTestId("licenses");
        await this.open();
    }

    async open(): Promise<void> {
        await this.page.byTestId("open-licenses").click();
        await this.licenses.waitForAttribute("data-test-open", true);
        await this.licenses.byTestId("license").at(0).waitForCount(1);
    }

    async close(): Promise<void> {
        await this.licenses.byTestId("close-licenses").click();
        await this.licenses.waitForAttribute("data-test-open", false);
    }

    /** The names of the licenses the list shows. */
    shownLicenses(): Promise<string[]> {
        return this.page.evaluate<string[]>(
            `[...document.querySelectorAll('${byTestId("license")}')].filter((row) => row.offsetParent).map((row) => row.textContent)`,
        );
    }

    async waitForAbout(expected: boolean): Promise<void> {
        const visibility = `getComputedStyle(${this.licenses.byTestId("about").lookup()}).visibility`;
        await this.page.waitFor(`${visibility} === "${expected ? "visible" : "hidden"}"`, `the About page ${expected ? "shows" : "is gone"}`);
    }
}

new Suite("Licenses").define((suite) => {
    suite.test(OpenLicenses, "the filter leaves the licenses it matches", async (fixture) => {
        const all = await fixture.shownLicenses();

        await fixture.licenses.byTestId("licenses-filter").click();
        await fixture.page.type(wanted);

        const shown = await fixture.shownLicenses();
        assert.ok(shown.length > 0 && shown.length < all.length, `${shown.length} of ${all.length} licenses are shown`);
        assert.ok(shown.every((name) => name.toLowerCase().includes(wanted)), shown.join(", "));
    });

    suite.test(OpenLicenses, "a clicked license shows its details", async (fixture) => {
        const [first] = await fixture.shownLicenses();

        await fixture.licenses.byTestId("license").at(0).click();

        const [name] = await fixture.licenses.byTestId("license-name").texts();
        assert.ok(name.length > 0 && first.startsWith(name), `"${name}" is shown for "${first}"`);
    });

    suite.test(OpenLicenses, "the licenses open on their own tab again after the About page was shown", async (fixture) => {
        await fixture.licenses.element(tabSelector, aboutTab).click();
        await fixture.waitForAbout(true);
        assert.deepEqual(await fixture.licenses.element(shownTabSelector).texts(), [aboutTab]);
        await fixture.close();

        await fixture.open();

        await fixture.waitForAbout(false);
        assert.deepEqual(await fixture.licenses.element(shownTabSelector).texts(), [licensesTab]);
    });
});
