import assert from "node:assert/strict";
import {confirmDialog, Fixture, OptionGroups, skipOnboarding, sshSession, Suite} from "../framework/index.ts";
import type {Application, Configuration, Home} from "../framework/index.ts";

const inheritableSection = "Inheritable Settings";
const pageSizeSetting = "setting-inheritable-queueOptions-liveQueuePageSize";
const startPausedSetting = "setting-inheritable-queueOptions-startInPausedState";
const filePermissionsSetting = "setting-inheritable-sftpOptions-downloadOptions-customFilePermissions";
const connectTimeoutSetting = "setting-inheritable-sshOptions-connectTimeoutSeconds";
const lineHeightSetting = "setting-inheritable-terminalOptions-lineHeight";
const letterSpacingSetting = "setting-inheritable-terminalOptions-letterSpacing";
const quitCharacterSetting = "setting-inheritable-termios-cc-VQUIT";
const hostSetting = "setting-session-sessionOptions-host";
const sessionConcurrencySetting = "setting-session-sftpOptions-concurrency";
const portSetting = "setting-session-sessionOptions-port";
const proxyPortSetting = "setting-inheritable-proxyOptions-port";
const sessionFilePermissionsSetting = "setting-session-sftpOptions-downloadOptions-customFilePermissions";
const tooLarge = "99999";
/** The switch in front of a setting that can be off, not the one that is its value. */
const activeSwitch = ".script-nui-switch";
const invalidField = "input:invalid";
/** The switch of a block of settings, in its header. */
const blockSwitch = ".settings-subgroup-header .script-nui-switch";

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
        name: "proxyOptions",
        settingId: proxyPortSetting,
        entry: (port) => ({mode: "Socks5", host: "proxy.test", port}),
        values: [1090, 1091, 1092],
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
        await page.press("Backspace");
        await page.type(value);
        await page.press("Tab");
    }

    /** Flips the switch in front of a setting that can be off. */
    async toggle(settingId: string): Promise<void> {
        await this.application.page.element(`[id="${settingId}"] ${activeSwitch}`).at(0).click();
    }

    /** Switches the block of settings around a setting on or off, in its expanded group. */
    async toggleBlockOf(settingId: string): Promise<void> {
        await this.application.page.element(`.settings-subgroup:has([id="${settingId}"]) ${blockSwitch}`).click();
    }

    /** Expands the group around a setting in the section of a server. */
    async expandGroupOf(settingId: string): Promise<void> {
        const header = this.application.page.element(`.settings-group:has([id="${settingId}"]) [data-test-id="settings-group-header"][data-test-collapsed]`);
        if (await header.exists()) {
            await header.click();
            await header.waitForCount(0);
        }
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
        super.configure(configuration, home);
        const noServer = {user: "test", privateKeyFile: "/nowhere/key", publicKeyFile: "/nowhere/key.pub"} as Parameters<typeof sshSession>[1];
        for (const [name, port] of Object.entries(this.ports))
            configuration.sessions[name] = sshSession(home, noServer, {host: `${name}.test`, port});
    }

    private showsServer = false;

    /** Shows a server, whose values are there once its host is. Leaving another server saves that one first. */
    async showServer(name: string): Promise<void> {
        const loads = await this.application.sessionConfigurations.loads();
        await this.application.page.byTestId("settings-section", {session: name}).click();
        await this.waitForFieldValue(hostSetting, `${name}.test`);
        if (this.showsServer)
            await this.application.sessionConfigurations.waitForLoads(loads + 1);
        this.showsServer = true;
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

    suite.test(OpenSettings, "an invalid number leaves the saved number of its group", async (fixture) => {
        await fixture.showInheritable();
        const groups = fixture.groupsOf(pageSizeSetting);
        await groups.select("default");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(pageSizeSetting, tooLarge));

        assert.equal(saved.queueOptions.default.liveQueuePageSize, 111);
        assert.equal(await fixture.isMarkedInvalid(pageSizeSetting), true);
    });

    suite.test(OpenSettings, "an invalid proxy port leaves the saved one of its group", async (fixture) => {
        const before = fixture.home.readConfiguration();
        await fixture.showInheritable();
        await fixture.groupsOf(proxyPortSetting).select("work");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(proxyPortSetting, tooLarge));

        assert.deepEqual(saved.proxyOptions, before.proxyOptions);
        assert.equal(await fixture.isMarkedInvalid(proxyPortSetting), true);
    });

    suite.test(OpenSettings, "invalid file permissions leave the saved ones", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(filePermissionsSetting).select("default");
        await fixture.configurationAfter(() => fixture.toggle(filePermissionsSetting));
        const before = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, "0640"));
        assert.notEqual(before.sftpOptions.default.downloadOptions.customFilePermissions, undefined);

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, "07777"));

        assert.deepEqual(saved.sftpOptions, before.sftpOptions);
    });

    suite.test(OpenSettings, "the download options of a group are switched off", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(filePermissionsSetting).select("default");

        const saved = await fixture.configurationAfter(() => fixture.toggleBlockOf(filePermissionsSetting));

        assert.equal(saved.sftpOptions.default.downloadOptions, undefined);
        assert.notEqual(saved.sftpOptions.default.uploadOptions, undefined);
    });

    suite.test(OpenSettingsWithServers, "the download options of a server are switched off", async (fixture) => {
        await fixture.showServer("first");
        await fixture.expandGroupOf(sessionFilePermissionsSetting);
        const on = await fixture.configurationAfter(() => fixture.toggleBlockOf(sessionFilePermissionsSetting));
        assert.notEqual(on.sessions.first.engine.sftpOptions.downloadOptions, undefined);

        const off = await fixture.configurationAfter(() => fixture.toggleBlockOf(sessionFilePermissionsSetting));

        assert.equal(off.sessions.first.engine.sftpOptions.downloadOptions, undefined);
    });

    suite.test(OpenSettings, "a control character is saved as the number that was typed", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(quitCharacterSetting).select("default");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(quitCharacterSetting, "26"));
        assert.equal(saved.termios.default.cc.VQUIT, 26);
        assert.equal(await fixture.fieldValue(quitCharacterSetting), "26");

        const afterInvalid = await fixture.configurationAfter(() => fixture.typeNumber(quitCharacterSetting, "999"));
        assert.equal(afterInvalid.termios.default.cc.VQUIT, 26);
        assert.equal(await fixture.isMarkedInvalid(quitCharacterSetting), true);
    });

    suite.test(OpenSettings, "file permissions beyond 16 bits are invalid, not cut", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(filePermissionsSetting).select("default");
        await fixture.configurationAfter(() => fixture.toggle(filePermissionsSetting));
        const before = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, "0640"));

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, "0200600"));

        assert.deepEqual(saved.sftpOptions, before.sftpOptions);
    });

    suite.test(OpenSettings, "the letter spacing is saved", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(letterSpacingSetting).select("default");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(letterSpacingSetting, "2"));

        assert.equal(saved.terminalOptions.default.letterSpacing, 2);
    });

    suite.test(OpenSettingsWithServers, "a port inserted without a key press is checked", async (fixture) => {
        await fixture.showServer("first");

        const saved = await fixture.configurationAfter(() => fixture.application.settings.enter(portSetting, tooLarge));

        assert.equal(saved.sessions.first.engine.port, 1081);
        assert.equal(await fixture.isMarkedInvalid(portSetting), true);
    });

    suite.test(OpenSettingsWithServers, "a server opened while a change is saved keeps its settings", async (fixture) => {
        const {page} = fixture.application;
        const expected = fixture.home.readConfiguration().sessions;
        await fixture.showInheritable();
        await fixture.groupsOf(pageSizeSetting).select("default");
        const calls = await page.holdBackendCalls("StateHolder::load");

        const saved = await fixture.configurationAfter(async () => {
            await fixture.typeNumber(pageSizeSetting, "555");
            await calls.waitForHeld(1);
            await page.byTestId("settings-section", {session: "second"}).click();
            await calls.waitForHeld(2);
            await calls.release();
        });

        assert.equal(saved.queueOptions.default.liveQueuePageSize, 555);
        assert.deepEqual(saved.sessions, expected);
        await fixture.waitForFieldValue(hostSetting, "second.test");
    });

    suite.test(OpenSettingsWithServers, "a server that is left before its settings are shown keeps them", async (fixture) => {
        const {page} = fixture.application;
        await fixture.showServer("first");
        const expected = fixture.home.readConfiguration().sessions;
        const calls = await page.holdBackendCalls("StateHolder::load");
        await fixture.configurationAfter(async () => {
            await page.byTestId("settings-section", {session: "second"}).click();
            await calls.waitForHeld(2);
            await page.byTestId("settings-section", {session: "first"}).click();
            await calls.waitForHeld(3);
            await calls.release();
        });

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(portSetting, "2221"));

        expected.first.engine.port = 2221;
        assert.deepEqual(saved.sessions, expected);
    });

    suite.test(OpenSettings, "a configuration that cannot be read is not overwritten", async (fixture) => {
        const {home, application} = fixture;
        await fixture.showInheritable();
        await fixture.groupsOf(pageSizeSetting).select("default");
        const readable = home.readConfiguration();
        home.editConfiguration((configuration) => {
            configuration.queueOptions.default.liveQueuePageSize = "many";
        });
        const saves = await application.page.holdBackendCalls("StateHolder::save");

        await fixture.typeNumber(pageSizeSetting, "555");
        // The page saves in the same step that opens the dialog, if it does.
        await confirmDialog(application).waitUntilOpen();
        assert.equal((await saves.heldArguments()).length, 0);

        await saves.release();
        await confirmDialog(application).press("ok");
        home.writeConfiguration(readable);
        const saved = await fixture.configurationAfter(() => fixture.typeNumber(pageSizeSetting, "556"));
        assert.equal(saved.queueOptions.default.liveQueuePageSize, 556);
    });

    for (const {description, text} of [{description: "an emptied field", text: ""}, {description: "a number with letters behind it", text: "12abc"}]) {
        suite.test(OpenSettings, `${description} leaves the saved number`, async (fixture) => {
            await fixture.showInheritable();
            await fixture.groupsOf(connectTimeoutSetting).select("default");

            const saved = await fixture.configurationAfter(() => fixture.typeNumber(connectTimeoutSetting, text));

            assert.equal(saved.sshOptions.default.connectTimeoutSeconds, 11);
            assert.equal(await fixture.isMarkedInvalid(connectTimeoutSetting), true);
        });
    }

    suite.test(OpenSettings, "emptied file permissions leave the saved ones", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(filePermissionsSetting).select("default");
        await fixture.configurationAfter(() => fixture.toggle(filePermissionsSetting));
        const before = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, "0640"));

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, ""));

        assert.deepEqual(saved.sftpOptions, before.sftpOptions);
    });

    suite.test(OpenSettings, "a number with decimal places is saved", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(lineHeightSetting).select("default");

        const saved = await fixture.configurationAfter(() => fixture.typeNumber(lineHeightSetting, "1.5"));
        assert.equal(saved.terminalOptions.default.lineHeight, 1.5);

        const afterInvalid = await fixture.configurationAfter(() => fixture.typeNumber(lineHeightSetting, "1,7"));
        assert.equal(afterInvalid.terminalOptions.default.lineHeight, 1.5);
        assert.equal(await fixture.isMarkedInvalid(lineHeightSetting), true);
    });

    suite.test(OpenSettings, "file permissions are shown as they are typed", async (fixture) => {
        await fixture.showInheritable();
        await fixture.groupsOf(filePermissionsSetting).select("default");
        await fixture.configurationAfter(() => fixture.toggle(filePermissionsSetting));

        for (const {text, permissions} of [{text: "0640", permissions: 0o640}, {text: "0000", permissions: 0}]) {
            const saved = await fixture.configurationAfter(() => fixture.typeNumber(filePermissionsSetting, text));

            assert.equal(saved.sftpOptions.default.downloadOptions.customFilePermissions, permissions);
            assert.equal(await fixture.fieldValue(filePermissionsSetting), text);
            assert.equal(await fixture.isMarkedInvalid(filePermissionsSetting), false);
        }
    });

    suite.test(OpenSettingsWithServers, "an invalid number of a server is no longer marked once its group is changed", async (fixture) => {
        await fixture.showServer("first");
        await fixture.expandGroupOf(sessionConcurrencySetting);
        const before = await fixture.configurationAfter(() => fixture.toggle(sessionConcurrencySetting));
        await fixture.configurationAfter(() => fixture.typeNumber(sessionConcurrencySetting, tooLarge));
        assert.equal(await fixture.isMarkedInvalid(sessionConcurrencySetting), true);

        const saved = await fixture.configurationAfter(() => fixture.groupsOf(sessionConcurrencySetting).select("work"));

        const {concurrency} = before.sessions.first.engine.sftpOptions;
        assert.equal(saved.sessions.first.engine.sftpOptions.concurrency, concurrency);
        assert.equal(await fixture.fieldValue(sessionConcurrencySetting), String(concurrency));
        assert.equal(await fixture.isMarkedInvalid(sessionConcurrencySetting), false);
    });

    suite.test(OpenSettings, "a group added while a number is invalid gets the saved number", async (fixture) => {
        await fixture.showInheritable();
        const groups = fixture.groupsOf(pageSizeSetting);
        await groups.select("default");
        const before = await fixture.configurationAfter(() => fixture.typeNumber(pageSizeSetting, tooLarge));

        const saved = await fixture.configurationAfter(() => groups.add("copy"));

        assert.deepEqual(saved.queueOptions, {...before.queueOptions, copy: before.queueOptions.default});
    });
});
