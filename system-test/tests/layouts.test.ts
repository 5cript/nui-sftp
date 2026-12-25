import assert from "node:assert/strict";
import {assertSameItems, defaultLayout, Fixture, shellSession, skipOnboarding, sshSession, Suite, terminalLayout} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

/**
 * One application with two local shells and a server in its settings. Local shells and servers each have a layout of
 * their own and one that both have under the same name. Nothing connects to the server, it only is of another type.
 */
/** A setting to change: the toolbar loads the session configurations after every saved change, whatever changed. */
const switchSetting = "setting-general-general-userInterface-showHiddenFilesLocally";

class ApplicationWithLayouts extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        const server = await this.startSshServer();
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions["laptop"] = shellSession();
            configuration.sessions["workstation"] = shellSession();
            configuration.sessions["test server"] = sshSession(home, server);
            configuration.sessionLayouts.shell["only for shells"] = terminalLayout();
            configuration.sessionLayouts.shell["terminal"] = terminalLayout();
            configuration.sessionLayouts.ssh["only for servers"] = terminalLayout();
            configuration.sessionLayouts.ssh["terminal"] = terminalLayout();
        });
        this.application = await this.startApplication({home});
    }
}

new Suite("Layouts").define((suite) => {
    suite.test(ApplicationWithLayouts, "the toolbar lists the layouts of the type of the selected session configuration", async (fixture) => {
        const {layouts, sessionConfigurations} = fixture.application;
        assert.equal(await sessionConfigurations.selected(), "laptop");
        assertSameItems(await layouts.list(), [defaultLayout, "only for shells", "terminal"]);
        await sessionConfigurations.select("test server");
        assertSameItems(await layouts.list(), [defaultLayout, "only for servers", "terminal"]);
    });

    suite.test(ApplicationWithLayouts, "the default layout is selected after the start", async (fixture) => {
        assert.equal(await fixture.application.layouts.selected(), defaultLayout);
    });

    suite.test(ApplicationWithLayouts, "a layout can be selected", async (fixture) => {
        const {layouts} = fixture.application;
        await layouts.select("terminal");
        assert.equal(await layouts.selected(), "terminal");
        await layouts.select(defaultLayout);
        assert.equal(await layouts.selected(), defaultLayout);
    });

    suite.test(ApplicationWithLayouts, "the selected layout stays for a session configuration of the same type", async (fixture) => {
        const {layouts, sessionConfigurations} = fixture.application;
        await layouts.select("only for shells");
        await sessionConfigurations.select("workstation");
        assert.equal(await layouts.selected(), "only for shells");
    });

    suite.test(ApplicationWithLayouts, "the selected layout stays when the other type has a layout of that name", async (fixture) => {
        const {layouts, sessionConfigurations} = fixture.application;
        await layouts.select("terminal");
        await sessionConfigurations.select("test server");
        assert.equal(await layouts.selected(), "terminal");
        await sessionConfigurations.select("laptop");
        assert.equal(await layouts.selected(), "terminal");
    });

    suite.test(ApplicationWithLayouts, "the default layout is selected when the other type has no layout of that name", async (fixture) => {
        const {layouts, sessionConfigurations} = fixture.application;
        await layouts.select("only for shells");
        await sessionConfigurations.select("test server");
        assert.equal(await layouts.selected(), defaultLayout);
        await sessionConfigurations.select("laptop");
        assert.equal(await layouts.selected(), defaultLayout);
    });

    suite.test(ApplicationWithLayouts, "the selected layout stays when a setting changes", async (fixture) => {
        const {layouts, sessionConfigurations, settings} = fixture.application;
        await sessionConfigurations.select("test server");
        await layouts.select("only for servers");
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.toggle(switchSetting);
        await sessionConfigurations.waitForLoads(loads + 1);
        assert.equal(await sessionConfigurations.selected(), "test server");
        assert.equal(await layouts.selected(), "only for servers");
    });
});
