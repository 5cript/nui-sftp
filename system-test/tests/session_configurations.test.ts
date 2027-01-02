import assert from "node:assert/strict";
import {assertSameItems, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

const sessionNames = ["build machine", "laptop", "workstation"];
/** A setting to change: the toolbar loads the session configurations after every saved change, whatever changed. */
const switchSetting = "setting-general-general-userInterface-showHiddenFilesLocally";

/** One application with three local shells in its settings. */
class ApplicationWithShells extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            for (const name of sessionNames)
                configuration.sessions[name] = shellSession();
        });
        this.application = await this.startApplication({home});
    }
}

new Suite("Session configurations").define((suite) => {
    suite.test(ApplicationWithShells, "the toolbar lists the session configurations of the settings", async (fixture) => {
        assertSameItems(await fixture.application.sessionConfigurations.list(), sessionNames);
    });

    suite.test(ApplicationWithShells, "the first session configuration is selected after the start", async (fixture) => {
        const {sessionConfigurations} = fixture.application;
        const [first] = await sessionConfigurations.list();
        assert.equal(await sessionConfigurations.selected(), first);
    });

    suite.test(ApplicationWithShells, "a session configuration can be selected", async (fixture) => {
        const {sessionConfigurations} = fixture.application;
        await sessionConfigurations.select("workstation");
        assert.equal(await sessionConfigurations.selected(), "workstation");
        await sessionConfigurations.select("laptop");
        assert.equal(await sessionConfigurations.selected(), "laptop");
    });

    suite.test(ApplicationWithShells, "the toolbar loaded the session configurations once after the start", async (fixture) => {
        assert.equal(await fixture.application.sessionConfigurations.loads(), 1);
    });

    suite.test(ApplicationWithShells, "the selected session configuration stays selected when a setting changes", async (fixture) => {
        const {sessionConfigurations, settings} = fixture.application;
        await sessionConfigurations.select("workstation");
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.toggle(switchSetting);
        await sessionConfigurations.waitForLoads(loads + 1);
        assert.equal(await sessionConfigurations.selected(), "workstation");
        assertSameItems(await sessionConfigurations.list(), sessionNames);
    });

    suite.test(ApplicationWithShells, "the toolbar loads the session configurations for a changed setting, not for opened settings", async (fixture) => {
        const {sessionConfigurations, settings} = fixture.application;
        await settings.open();
        assert.equal(await sessionConfigurations.loads(), 1);
        await settings.toggle(switchSetting);
        await sessionConfigurations.waitForLoads(2);
        await settings.close();
        assert.equal(await sessionConfigurations.loads(), 2);
    });

    suite.test(ApplicationWithShells, "a deleted session configuration leaves the toolbar", async (fixture) => {
        const {sessionConfigurations, settings} = fixture.application;
        await sessionConfigurations.select("workstation");
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.deleteSession("laptop");
        await sessionConfigurations.waitForLoads(loads + 1);
        assertSameItems(await sessionConfigurations.list(), ["build machine", "workstation"]);
        assert.equal(await sessionConfigurations.selected(), "workstation");
    });

    suite.test(ApplicationWithShells, "the first session configuration is selected when the selected one is deleted", async (fixture) => {
        const {sessionConfigurations, settings} = fixture.application;
        await sessionConfigurations.select("workstation");
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.deleteSession("workstation");
        await sessionConfigurations.waitForLoads(loads + 1);
        const left = await sessionConfigurations.list();
        assertSameItems(left, ["build machine", "laptop"]);
        assert.equal(await sessionConfigurations.selected(), left[0]);
    });

    suite.test(Fixture, "the toolbar sorts the session configurations by their sort text or name, in any case", async (fixture) => {
        const home = await fixture.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["Mini"] = shellSession();
            configuration.sessions["laptop"] = shellSession();
            configuration.sessions["server"] = {...shellSession(), orderBy: "aaa"};
            configuration.sessions["Backup"] = {...shellSession(), orderBy: "zzz"};
        });
        const application = await fixture.startApplication({home});
        assert.deepEqual(await application.sessionConfigurations.list(), ["server", "laptop", "Mini", "Backup"]);
    });

    suite.test(Fixture, "a new home has no session configurations", async (fixture) => {
        const application = await fixture.startApplication({home: await fixture.createConfiguredHome(skipOnboarding)});
        assert.deepEqual(await application.sessionConfigurations.list(), []);
        assert.equal(await application.sessionConfigurations.selected(), "");
    });
});
