import assert from "node:assert/strict";
import {Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, Configuration, Home} from "../framework/index.ts";

const sessionName = "behind the proxy";
const socks5 = "SOCKS5";
const httpConnect = "HTTP CONNECT";
const noProxy = "No proxy";
const fromEnvironment = "From environment variables";

type Scope = "inheritable" | "session";

/** The ids the proxy settings have in a scope. */
function settingsOf(scope: Scope) {
    const id = (name: string) => `setting-${scope}-proxyOptions-${name}`;
    return {
        mode: id("mode"),
        host: id("host"),
        port: id("port"),
        user: id("user"),
        remoteNameResolution: id("remoteNameResolution"),
        bypassHosts: id("bypassHosts"),
    };
}

const group = settingsOf("inheritable");
const session = settingsOf("session");
const sessionType = "setting-session-sessionOptions-terminalEngineType";
const languageSetting = "setting-general-general-localization-language";
const ftpPort = "setting-session-ftpSessionOptions-port";
const jump = "setting-session-sshOptions-proxyJump";
const command = "setting-session-sshOptions-proxyCommand";

/** A session on a server that no test connects to. */
function serverSession(type: "ssh" | "ftp", engine: Record<string, unknown> = {}) {
    return {
        ...shellSession(),
        type,
        engine: {
            host: "server.test",
            port: type === "ssh" ? 22 : 21,
            users: [],
            remoteFavorites: [],
            maxReconnectAttempts: 0,
            maxReconnectBackoffMs: 16000,
            ...(type === "ssh" ? {openSftpByDefault: true, sshOptions: {$ref: "default"}} : {tlsMode: "Plain", ftpOptions: {$ref: "default"}}),
            sftpOptions: {$ref: "default"},
            proxyOptions: {$ref: "default"},
            ...engine,
        },
    };
}

/** An application with the settings open, on a home with the sessions and proxy options of the fixture. */
class OpenSettings extends Fixture {
    home!: Home;
    application!: Application;

    protected configure(_configuration: Configuration): void {}

    protected environment(): Record<string, string> {
        return {};
    }

    override async setup(): Promise<void> {
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            this.configure(configuration);
        });
        this.application = await this.startApplication({home: this.home, environment: this.environment()});
        await this.application.settings.open();
    }

    /** Runs the change and waits until the application saved it. */
    async change(change: () => Promise<void>): Promise<void> {
        const {sessionConfigurations} = this.application;
        const loads = await sessionConfigurations.loads();
        await change();
        await sessionConfigurations.waitForLoads(loads + 1);
    }

    async restart(): Promise<void> {
        await this.application.restart();
        await this.application.settings.open();
    }
}

/** The default group has a SOCKS5 proxy, a session of each protocol inherits it. */
class SessionsWithAProxy extends OpenSettings {
    protected override configure(configuration: Configuration): void {
        configuration.proxyOptions = {default: {mode: "Socks5", host: "proxy.test", port: 1081, bypassHosts: ["localhost"]}};
        configuration.sessions[sessionName] = serverSession("ssh");
        configuration.sessions["files"] = serverSession("ftp");
        configuration.sessions["jumping"] = serverSession("ssh", {sshOptions: {$ref: "default", proxyJump: "bastion.test"}});
    }
}

/** The page of Windows, where libssh has no ProxyJump and ProxyCommand. Both are set, as on another system. */
class SettingsOnWindows extends OpenSettings {
    protected override configure(configuration: Configuration): void {
        configuration.sshOptions = {default: {}, commanding: {proxyCommand: "nc %h %p"}};
        configuration.sessions[sessionName] = serverSession("ssh");
        configuration.sessions["jumping"] = serverSession("ssh", {sshOptions: {$ref: "default", proxyJump: "bastion.test"}});
        configuration.sessions["inheriting"] = serverSession("ssh", {sshOptions: {$ref: "commanding"}});
    }

    protected override environment(): Record<string, string> {
        return {NUI_SFTP_TEST_LOCAL_PLATFORM: "windows"};
    }
}

/** A session refers to a proxy group that was removed. */
class SessionOnARemovedGroup extends OpenSettings {
    protected override configure(configuration: Configuration): void {
        configuration.proxyOptions = {default: {mode: "Socks5", host: "proxy.test"}};
        configuration.sessions[sessionName] = serverSession("ssh", {proxyOptions: {$ref: "removed"}});
    }
}

class ProxyEnvironment extends OpenSettings {
    protected override configure(configuration: Configuration): void {
        configuration.proxyOptions = {default: {mode: "Environment"}};
        configuration.sessions[sessionName] = serverSession("ssh");
    }

    protected override environment(): Record<string, string> {
        return {ALL_PROXY: "socks5h://user:secret@all.test:1081", ftp_proxy: "socks4://user:secret@files.test", NO_PROXY: "localhost"};
    }
}

class FtpProxyEnvironment extends ProxyEnvironment {
    protected override configure(configuration: Configuration): void {
        super.configure(configuration);
        configuration.sessions[sessionName] = serverSession("ftp");
    }
}

new Suite("Proxy settings").define((suite) => {
    suite.test(OpenSettings, "the default group takes a proxy, which survives a restart", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        assert.equal(await settings.isShown(group.host), false);
        assert.equal(await settings.choice(group.mode), noProxy);

        await fixture.change(() => settings.choose(group.mode, socks5));
        await fixture.change(() => settings.toggle(group.host));
        await fixture.change(() => settings.enter(group.host, "proxy.test"));
        await fixture.change(() => settings.toggle(group.port));
        await fixture.change(() => settings.enter(group.port, "1081"));
        await fixture.change(() => settings.toggle(group.bypassHosts));
        await fixture.change(() => settings.addTag(group.bypassHosts, "localhost, 10.0.0.0/8"));

        const expected = {mode: "Socks5", host: "proxy.test", port: 1081, bypassHosts: ["localhost", "10.0.0.0/8"]};
        assert.deepEqual(fixture.home.readConfiguration().proxyOptions, {default: expected});
        assert.deepEqual(await settings.tags(group.bypassHosts), expected.bypassHosts);

        await fixture.restart();
        await settings.showInheritable();
        assert.equal(await settings.isShown(group.host), true);
        assert.equal(await settings.choice(group.mode), socks5);
        assert.equal(await settings.fieldText(group.host), "proxy.test");
        assert.equal(await settings.fieldText(group.port), "1081");
        assert.deepEqual(await settings.tags(group.bypassHosts), expected.bypassHosts);
    });

    suite.test(OpenSettings, "each mode shows the settings it uses", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        const shown = async () => {
            const names = Object.entries(group).filter(([name]) => name !== "mode");
            const states = await Promise.all(names.map(async ([name, id]) => ((await settings.isShown(id)) ? name : null)));
            return states.filter((name) => name !== null);
        };
        await settings.isShown(group.mode);
        assert.deepEqual(await shown(), []);
        await fixture.change(() => settings.choose(group.mode, socks5));
        assert.deepEqual(await shown(), ["host", "port", "user", "remoteNameResolution", "bypassHosts"]);
        await fixture.change(() => settings.choose(group.mode, httpConnect));
        assert.deepEqual(await shown(), ["host", "port", "user", "bypassHosts"]);
        await fixture.change(() => settings.choose(group.mode, fromEnvironment));
        assert.deepEqual(await shown(), []);
        await fixture.change(() => settings.choose(group.mode, noProxy));
        assert.deepEqual(await shown(), []);
    });

    suite.test(SessionsWithAProxy, "a session inherits the proxy of its group and overrides the mode", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        assert.equal(await settings.isShown(session.host), true);
        assert.equal(await settings.choice(session.mode), socks5);
        assert.equal(await settings.fieldText(session.host), "proxy.test");
        assert.equal(await settings.fieldText(session.port), "1081");
        assert.deepEqual(await settings.tags(session.bypassHosts), ["localhost"]);
        assert.equal(await settings.tagsAreEditable(session.bypassHosts), false);

        const groups = fixture.home.readConfiguration().proxyOptions;
        await fixture.change(() => settings.toggle(session.mode));
        await fixture.change(() => settings.choose(session.mode, noProxy));
        assert.equal(await settings.isShown(session.host), false);
        const written = fixture.home.readConfiguration();
        assert.deepEqual(written.sessions[sessionName].engine.proxyOptions, {$ref: "default", mode: "None"});
        assert.deepEqual(written.sessions["files"].engine.proxyOptions, {$ref: "default"});
        assert.deepEqual(written.proxyOptions, groups);

        await fixture.restart();
        await settings.showSession(sessionName);
        assert.equal(await settings.isShown(session.host), false);
        assert.equal(await settings.choice(session.mode), noProxy);
        // Leaving a session's settings saves it, a later change must not take that save for its own.
        await fixture.change(() => settings.showSession("files"));
        assert.equal(await settings.isShown(session.host), true);
        assert.equal(await settings.choice(session.mode), socks5);

        await fixture.change(() => settings.showSession(sessionName));
        await fixture.change(() => settings.reset(session.mode));
        assert.equal(await settings.choice(session.mode), socks5);
        assert.deepEqual(fixture.home.readConfiguration().sessions[sessionName].engine.proxyOptions, {$ref: "default"});

        await fixture.change(() => settings.toggle(session.bypassHosts));
        assert.equal(await settings.tagsAreEditable(session.bypassHosts), true);
    });

    suite.test(SessionOnARemovedGroup, "a session on a removed group shows the default group its connects use", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        assert.equal(await settings.isShown(session.host), true);
        assert.equal(await settings.choice(session.mode), socks5);
        assert.equal(await settings.fieldText(session.host), "proxy.test");
    });

    suite.test(SessionsWithAProxy, "the notices follow the protocol and the jump host of the session", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession("files");
        const [dataConnections] = await settings.proxyNotices(session.mode, 1);
        assert.match(dataConnections!.text, /^FTP: /);

        await settings.showSession(sessionName);
        assert.deepEqual(await settings.proxyNotices(session.mode, 0), []);

        await settings.showSession("jumping");
        const [refused] = await settings.proxyNotices(session.mode, 1);
        assert.equal(refused!.style, "danger");
        assert.match(refused!.text, /only connect if its server is covered by Hosts Without Proxy/);
    });

    suite.test(SessionsWithAProxy, "Proxy Jump and Proxy Command can be set, which the proxy settings tell about", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        await fixture.change(() => settings.toggle(command));
        await fixture.change(() => settings.enter(command, "nc %h %p"));
        await settings.proxyNotices(session.mode, 1);
        await fixture.change(() => settings.toggle(command));
        await settings.proxyNotices(session.mode, 0);
        await fixture.change(() => settings.toggle(jump));
        await fixture.change(() => settings.enter(jump, "bastion.test"));
        await settings.proxyNotices(session.mode, 1);
        await settings.waitForNotice(null);

        const written = fixture.home.readConfiguration().sessions[sessionName].engine.sshOptions;
        assert.deepEqual(written, {$ref: "default", proxyJump: "bastion.test"});
    });

    suite.test(SettingsOnWindows, "Proxy Jump and Proxy Command cannot be set on Windows and say so", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        for (const setting of [command, jump])
            assert.deepEqual(await settings.usable(setting), {switch: false, field: false});
        assert.match((await settings.noticeBelow(command))!, /^Proxy Command is not available on Windows/);
        assert.match((await settings.noticeBelow(jump))!, /^Proxy Jump is not available on Windows/);
    });

    suite.test(SettingsOnWindows, "a Proxy Jump of another system can be switched off on Windows", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession("jumping");
        assert.equal(await settings.fieldText(jump), "bastion.test");
        assert.deepEqual(await settings.usable(jump), {switch: true, field: false});
        await fixture.change(() => settings.toggle(jump));
        assert.deepEqual(await settings.usable(jump), {switch: false, field: false});
        assert.deepEqual(fixture.home.readConfiguration().sessions["jumping"].engine.sshOptions, {$ref: "default"});
    });

    suite.test(SettingsOnWindows, "a session on Windows turns an inherited Proxy Command off with none", async (fixture) => {
        const {settings} = fixture.application;
        const written = () => fixture.home.readConfiguration().sessions["inheriting"].engine.sshOptions;
        await settings.showSession("inheriting");
        assert.equal(await settings.fieldText(command), "nc %h %p");
        assert.deepEqual(await settings.usable(command), {switch: true, field: false});

        await fixture.change(() => settings.toggle(command));
        assert.deepEqual(await settings.usable(command), {switch: true, field: true});
        await fixture.change(() => settings.enter(command, "none"));
        assert.deepEqual(written(), {$ref: "commanding", proxyCommand: "none"});

        await fixture.change(() => settings.toggle(command));
        assert.deepEqual(written(), {$ref: "commanding"});
        assert.deepEqual(await settings.usable(command), {switch: true, field: false});
    });

    suite.test(OpenSettings, "a proxy without a host says that sessions will not connect", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        await fixture.change(() => settings.choose(group.mode, httpConnect));
        const [missing] = await settings.proxyNotices(group.mode, 2);
        assert.equal(missing!.style, "danger");
        assert.match(missing!.text, /^No proxy host is set/);
        await fixture.change(() => settings.toggle(group.host));
        await fixture.change(() => settings.enter(group.host, "proxy.test"));
        const [dataConnections] = await settings.proxyNotices(group.mode, 1);
        assert.match(dataConnections!.text, /^FTP: /);
    });

    suite.test(SessionsWithAProxy, "a session keeps its proxy when its type changes", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession("files");
        await fixture.change(() => settings.toggle(session.mode));
        await fixture.change(() => settings.choose(session.mode, httpConnect));
        await fixture.change(() => settings.choose(sessionType, "SSH"));
        assert.equal(await settings.choice(session.mode), httpConnect);
        assert.equal(await settings.fieldText(session.host), "proxy.test");
        const written = fixture.home.readConfiguration().sessions["files"];
        assert.equal(written.type, "ssh");
        assert.deepEqual(written.engine.proxyOptions, {$ref: "default", mode: "HttpConnect"});
    });

    suite.test(SessionsWithAProxy, "a setting that is switched off shows its default, switched on again its value", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession("files");
        await fixture.change(() => settings.enter(ftpPort, "2121"));
        await fixture.change(() => settings.toggle(ftpPort));
        assert.equal(await settings.fieldText(ftpPort), "21");
        await fixture.change(() => settings.toggle(ftpPort));
        assert.equal(await settings.fieldText(ftpPort), "2121");
    });

    suite.test(ProxyEnvironment, "the settings show the proxies of the environment without their passwords", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        const [ssh, ftp, exceptions] = await settings.proxyNotices(group.mode, 3);
        assert.equal(ssh!.text, "SSH, SFTP: socks5h://user:***@all.test:1081 (from ALL_PROXY)");
        assert.equal(ftp!.style, "danger");
        assert.equal(
            ftp!.text,
            "FTP: The proxy in ftp_proxy cannot be used: the scheme 'socks4' is not supported (socks5, socks5h, socks and http are). " +
                'Choose "No proxy" to connect directly.',
        );
        assert.equal(exceptions!.text, "SSH, SFTP, FTP: connects directly to localhost");
        assert.equal((await fixture.application.page.evaluate<string>("document.documentElement.outerHTML")).includes("secret"), false);

        await settings.showSession(sessionName);
        const [own] = await settings.proxyNotices(session.mode, 2);
        assert.equal(own!.text, ssh!.text);
    });

    suite.test(FtpProxyEnvironment, "why a proxy variable cannot be used is told in the user's language", async (fixture) => {
        const {settings} = fixture.application;
        await fixture.change(() => settings.choose(languageSetting, "Deutsch"));
        await settings.showSession(sessionName);
        const [notice] = await settings.proxyNotices(session.mode, 2);
        assert.equal(
            notice!.text,
            "FTP: Der Proxy in ftp_proxy kann nicht verwendet werden: Das Schema 'socks4' wird nicht unterstützt (nur socks5, socks5h, socks und http). " +
                'Wählen Sie "Kein Proxy", um direkt zu verbinden.',
        );
    });

    suite.test(SessionsWithAProxy, "the list of hosts without proxy keeps its hosts and follows the language", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        await fixture.change(() => settings.toggle(session.bypassHosts));
        await fixture.change(() => settings.addTag(session.bypassHosts, "example.test"));
        assert.equal(await settings.fieldPlaceholder(session.bypassHosts), "Add a host, then press Enter");

        // Leaving a session's settings saves it.
        await fixture.change(() => settings.showGeneral());
        await fixture.change(() => settings.choose(languageSetting, "Deutsch"));
        await settings.showSession(sessionName);
        assert.equal(await settings.fieldPlaceholder(session.bypassHosts), "Host eingeben, dann Enter drücken");
        const shown = await settings.tags(session.bypassHosts);
        assert.ok(shown.includes("example.test"));

        await fixture.change(() => settings.addTag(session.bypassHosts, "10.0.0.0/8"));
        assert.deepEqual(await settings.tags(session.bypassHosts), [...shown, "10.0.0.0/8"]);
        assert.deepEqual(fixture.home.readConfiguration().sessions[sessionName].engine.proxyOptions.bypassHosts, [...shown, "10.0.0.0/8"]);
    });

    suite.test(OpenSettings, "an environment without proxy variables is said to have none", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        assert.deepEqual(await settings.proxyNotices(group.mode, 0), []);
        await fixture.change(() => settings.choose(group.mode, fromEnvironment));
        const [notice] = await settings.proxyNotices(group.mode, 1);
        assert.match(notice!.text, /^nui-sftp sees no proxy variables/);
    });
});
