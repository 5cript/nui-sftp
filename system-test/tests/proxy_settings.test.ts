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

class ProxyEnvironment extends OpenSettings {
    protected override configure(configuration: Configuration): void {
        configuration.sessions[sessionName] = serverSession("ssh");
    }

    protected override environment(): Record<string, string> {
        return {ALL_PROXY: "socks5h://user:secret@all.test:1081", ftp_proxy: "socks4://user:secret@files.test", NO_PROXY: "localhost"};
    }
}

new Suite("Proxy settings").define((suite) => {
    suite.test(OpenSettings, "the default group takes a proxy, which survives a restart", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        assert.equal(await settings.isShown(group.host), false);
        assert.equal(await settings.choice(group.mode), fromEnvironment);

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
        await settings.showSession("files");
        assert.equal(await settings.isShown(session.host), true);
        assert.equal(await settings.choice(session.mode), socks5);

        await settings.showSession(sessionName);
        await fixture.change(() => settings.reset(session.mode));
        assert.equal(await settings.choice(session.mode), socks5);
        assert.deepEqual(fixture.home.readConfiguration().sessions[sessionName].engine.proxyOptions, {$ref: "default"});

        await fixture.change(() => settings.toggle(session.bypassHosts));
        assert.equal(await settings.tagsAreEditable(session.bypassHosts), true);
    });

    suite.test(SessionsWithAProxy, "the notices follow the protocol and the jump host of the session", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showSession(sessionName);
        assert.deepEqual(await settings.proxyNotices(session.mode, 0), []);

        await settings.showSession("files");
        const [dataConnections] = await settings.proxyNotices(session.mode, 1);
        assert.match(dataConnections!.text, /^FTP: /);

        await settings.showSession("jumping");
        const [refused] = await settings.proxyNotices(session.mode, 1);
        assert.equal(refused!.style, "danger");
        assert.match(refused!.text, /will not connect/);
    });

    suite.test(ProxyEnvironment, "the settings show the proxies of the environment without their passwords", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        const [ssh, ftp, exceptions] = await settings.proxyNotices(group.mode, 3);
        assert.equal(ssh!.text, "SSH, SFTP: socks5h://user:***@all.test:1081 (from ALL_PROXY)");
        assert.equal(ftp!.style, "danger");
        assert.match(ftp!.text, /^FTP: The proxy in ftp_proxy cannot be used: /);
        assert.equal(exceptions!.text, "SSH, SFTP, FTP: connects directly to localhost");
        assert.equal((await fixture.application.page.evaluate<string>("document.documentElement.outerHTML")).includes("secret"), false);

        await settings.showSession(sessionName);
        const [own] = await settings.proxyNotices(session.mode, 2);
        assert.equal(own!.text, ssh!.text);
    });

    suite.test(OpenSettings, "an environment without proxy variables is said to have none", async (fixture) => {
        const {settings} = fixture.application;
        await settings.showInheritable();
        const [notice] = await settings.proxyNotices(group.mode, 1);
        assert.match(notice!.text, /^nui-sftp sees no proxy variables/);
    });
});
