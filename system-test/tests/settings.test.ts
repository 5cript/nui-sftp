import assert from "node:assert/strict";
import {Fixture, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

const sectionsSelector = ".settings-page-sections";

/** One application whose first start is over, so nothing covers its page. */
class StartedApplication extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        this.application = await this.startApplication({home: await this.createConfiguredHome(skipOnboarding)});
    }
}

new Suite("Settings").define((suite) => {
    suite.test(StartedApplication, "the settings are closed after the start", async (fixture) => {
        assert.equal(await fixture.application.settings.isOpen(), false);
    });

    suite.test(StartedApplication, "the settings are prepared before they are opened", async (fixture) => {
        await fixture.application.page.element(sectionsSelector).waitForCount(1);
        assert.equal(await fixture.application.settings.isOpen(), false);
    });

    suite.test(StartedApplication, "the settings open and close", async (fixture) => {
        const {settings} = fixture.application;
        await settings.open();
        assert.equal(await settings.isOpen(), true);
        await settings.close();
        assert.equal(await settings.isOpen(), false);
    });

    suite.test(Fixture, "the settings of two applications open independently", async (fixture) => {
        const home = await fixture.createConfiguredHome(skipOnboarding);
        const first = await fixture.startApplication({home, name: "first"});
        const second = await fixture.startApplication({home, name: "second"});
        await first.settings.open();
        assert.equal(await first.settings.isOpen(), true);
        assert.equal(await second.settings.isOpen(), false);
    });
});
