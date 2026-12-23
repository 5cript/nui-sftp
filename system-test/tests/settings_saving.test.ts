import assert from "node:assert/strict";
import {confirmDialog, Fixture, OptionGroups, skipOnboarding, sshSession, Suite} from "../framework/index.ts";
import type {Application, Configuration, Home} from "../framework/index.ts";

const inheritableSection = "Inheritable Settings";
const pageSizeSetting = "setting-inheritable-queueOptions-liveQueuePageSize";
const startPausedSetting = "setting-inheritable-queueOptions-startInPausedState";
const hostSetting = "setting-session-sessionOptions-host";
const portSetting = "setting-session-sessionOptions-port";
const tooLarge = "99999";
/** The switch in front of a setting that can be off, not the one that is its value. */
const activeSwitch = ".script-nui-switch";
const invalidField = "input:invalid";

/** One setting per kind of options: where it is on the page and in an entry of the configuration. */
interface OptionKind {
    name: string;
    settingId: string;
    entry: (value: any) => Record<string, any>;
    /** What the groups api, default and work hold. */
    values: [unknown, unknown, unknown];
}

const optionKinds: OptionKind[] = [
    {
        name: "sshOptions",
        settingId: "setting-inheritable-sshOptions-connectTimeoutSeconds",
        entry: (connectTimeoutSeconds) => ({connectTimeoutSeconds}),
        values: [10, 11, 12],
    },
    {
        name: "ftpOptions",
        settingId: "setting-inheritable-ftpOptions-connectTimeoutSeconds",
        entry: (connectTimeoutSeconds) => ({connectTimeoutSeconds}),
        values: [10, 11, 12],
    },
    {
        name: "sftpOptions",
        settingId: "setting-inheritable-sftpOptions-concurrency",
        entry: (concurrency) => ({concurrency}),
        values: [3, 4, 5],
    },
    {
        name: "terminalOptions",
        settingId: "setting-inheritable-terminalOptions-fontSize",
        entry: (fontSize) => ({fontSize}),
        values: [10, 11, 12],
    },
    {
        name: "queueOptions",
        settingId: pageSizeSetting,
        entry: (liveQueuePageSize) => ({liveQueuePageSize}),
        values: [110, 111, 112],
    },
    {
        name: "historyOptions",
        settingId: "setting-inheritable-historyOptions-captureMode",
        entry: (captureMode) => ({captureMode}),
        values: ["off", "simple", "smart"],
    },
    {
        name: "termios",
        settingId: "setting-inheritable-termios-cc-VINTR",
        entry: (VINTR) => ({cc: {VINTR}}),
        values: [1, 2, 3],
    },
];

/** An application with its settings open. Its option groups api, default and work differ in one value per kind. */
class OpenSettings extends Fixture {
    home!: Home;
    application!: Application;

    protected configure(configuration: Configuration, _home: Home): void {
        for (const {name, entry, values} of optionKinds) {
            const base = configuration[name].default;
            for (const [index, group] of ["api", "default", "work"].entries()) {
                const change = entry(values[index]);
                configuration[name][group] = {...base, ...change, ...(change.cc && {cc: {...base.cc, ...change.cc}})};
            }
        }
    }

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            this.configure(configuration, home);
        });
        this.application = await this.startApplication({home: this.home});
        await this.application.settings.open();
    }

    groupsOf(settingId: string): OptionGroups {
        return new OptionGroups(this.application, settingId);
    }

    async showInheritable(): Promise<void> {
        await this.application.page.element(".settings-page-section-selector", inheritableSection).click();
    }

    /** Runs an action that saves the settings once and resolves the configuration after the save. */
    async configurationAfter(action: () => Promise<void>): Promise<Configuration> {
        const loads = await this.application.sessionConfigurations.loads();
        await action();
        await this.application.sessionConfigurations.waitForLoads(loads + 1);
        return this.home.readConfiguration();
    }

    /** Types into the field of a number with the keyboard, which checks each key, and leaves the field. */
    async typeNumber(settingId: string, value: string): Promise<void> {
        const {page} = this.application;
        await page.element(`[id="${settingId}"] .script-nui-text-input`).click();
        await page.press("Control+A");
        await page.type(value);
        await page.press("Tab");
    }

    /** Flips the switch in front of a setting that can be off. */
    async toggle(settingId: string): Promise<void> {
        await this.application.page.element(`[id="${settingId}"] ${activeSwitch}`).at(0).click();
    }

    fieldValue(settingId: string): Promise<string> {
        return this.application.page.evaluate(`document.querySelector('[id="${settingId}"] .script-nui-text-input').value`);
    }

    async waitForFieldValue(settingId: string, value: string): Promise<void> {
        const field = JSON.stringify(`[id="${settingId}"] .script-nui-text-input`);
        await this.application.page.waitFor(`document.querySelector(${field}).value === ${JSON.stringify(value)}`, `${value} in ${settingId}`);
    }

    async isMarkedInvalid(settingId: string): Promise<boolean> {
        return this.application.page.element(`[id="${settingId}"] ${invalidField}`).exists();
    }
}

/** An application with its settings open and two servers, both with a port of their own. */
class OpenSettingsWithServers extends OpenSettings {
    protected readonly ports: Record<string, number> = {first: 1081, second: 1082};

    protected override configure(configuration: Configuration, home: Home): void {
        const noServer = {user: "test", privateKeyFile: "/nowhere/key", publicKeyFile: "/nowhere/key.pub"} as Parameters<typeof sshSession>[1];
        for (const [name, port] of Object.entries(this.ports))
            configuration.sessions[name] = sshSession(home, noServer, {host: `${name}.test`, port});
    }

    /** Shows a server, whose values are there once its host is. */
    async showServer(name: string): Promise<void> {
        await this.application.page.byTestId("settings-section", {session: name}).click();
        await this.waitForFieldValue(hostSetting, `${name}.test`);
    }
}

class OpenSettingsWithServersOnOnePort extends OpenSettingsWithServers {
    protected override readonly ports: Record<string, number> = {first: 1081, second: 1081};
}

/** The option groups of every kind in the configuration. */
function optionsOf(configuration: Configuration): Record<string, any> {
    return Object.fromEntries(optionKinds.map(({name}) => [name, configuration[name]]));
}

new Suite("Saving the settings").define((suite) => {
    for (const {name, settingId, values} of optionKinds) {
        suite.test(OpenSettings, `removing a group of the ${name} leaves the other groups as they are`, async (fixture) => {
            const expected = optionsOf(fixture.home.readConfiguration());
            delete expected[name].work;
            await fixture.showInheritable();
            const groups = fixture.groupsOf(settingId);
            await groups.select("work");

            const saved = await fixture.configurationAfter(() => groups.removeSelected());

            assert.deepEqual(optionsOf(saved), expected);
            if (typeof values[0] === "number")
                await fixture.waitForFieldValue(settingId, String(values[0]));
        });
    }

    suite.test(OpenSettings, "adding a group under a name that is taken leaves both groups as they are", async (fixture) => {
        const expected = optionsOf(fixture.home.readConfiguration());
        await fixture.showInheritable();
        const groups = fixture.groupsOf(pageSizeSetting);
        await groups.select("work");
        await groups.add("default");
        await confirmDialog(fixture.application).press("ok");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(pageSizeSetting, "555"));

        expected.queueOptions.work.liveQueuePageSize = 555;
        assert.deepEqual(optionsOf(saved), expected);
    });

    suite.test(OpenSettingsWithServers, "a port is reset after an invalid port of another server", async (fixture) => {
        await fixture.showServer("first");
        await fixture.configurationAfter(() => fixture.typeNumber(portSetting, tooLarge));
        await fixture.showServer("second");
        assert.equal(await fixture.isMarkedInvalid(portSetting), false);

        const saved = await fixture.configurationAfter(() => fixture.application.settings.reset(portSetting));

        assert.equal(saved.sessions.first.engine.port, 1081);
        assert.equal(saved.sessions.second.engine.port, undefined);
    });

    suite.test(OpenSettingsWithServersOnOnePort, "a server shows its own port after an invalid port of another one", async (fixture) => {
        await fixture.showServer("first");
        await fixture.configurationAfter(() => fixture.typeNumber(portSetting, tooLarge));

        await fixture.showServer("second");

        assert.equal(await fixture.fieldValue(portSetting), "1081");
        assert.equal(await fixture.isMarkedInvalid(portSetting), false);
    });

    suite.test(OpenSettingsWithServers, "a port is switched off after an invalid value", async (fixture) => {
        await fixture.showServer("first");
        await fixture.configurationAfter(() => fixture.typeNumber(portSetting, tooLarge));

        const saved = await fixture.configurationAfter(() => fixture.toggle(portSetting));

        assert.equal(saved.sessions.first.engine.port, undefined);
        assert.equal(await fixture.isMarkedInvalid(portSetting), false);
    });

    suite.test(OpenSettings, "an invalid number in one group does not reach the next group", async (fixture) => {
        await fixture.showInheritable();
        const groups = fixture.groupsOf(pageSizeSetting);
        await groups.select("default");
        await fixture.configurationAfter(() => fixture.typeNumber(pageSizeSetting, tooLarge));
        await groups.select("work");
        await fixture.waitForFieldValue(pageSizeSetting, "112");
        assert.equal(await fixture.isMarkedInvalid(pageSizeSetting), false);

        const saved = await fixture.configurationAfter(() => fixture.toggle(startPausedSetting));

        assert.equal(saved.queueOptions.work.liveQueuePageSize, 112);
    });
});
