// What one test works with. Every test names its fixture class and gets an instance of its own: created before the
// test, set up, handed to the test body, torn down. A test that needs nothing uses Fixture itself.
//
// Every test starts from a clean slate. Its directory is empty, its homes are new and empty, and no application
// and no server runs. Whatever state a test needs, its fixture or the test itself creates.
import fs from "node:fs";
import path from "node:path";
import {Application} from "./application.ts";
import {defaultApplicationName} from "./application_options.ts";
import type {ApplicationOptions} from "./application_options.ts";
import {Home} from "./home.ts";
import type {Configuration} from "./home.ts";
import type {ContainerServer} from "./container_server.ts";
import {defaultFtpServerName, FtpServer} from "./ftp_server.ts";
import type {FtpServerOptions} from "./ftp_server.ts";
import {IsolatedNetwork} from "./network.ts";
import {fileNameOf, hostNameOf} from "./paths.ts";
import {defaultProxyServerName, ProxyServer} from "./proxy_server.ts";
import type {ProxyServerOptions} from "./proxy_server.ts";
import {defaultRelayName, Relay} from "./relay.ts";
import type {RelayOptions, RelayTarget} from "./relay.ts";
import {defaultSshServerName, SshServer} from "./ssh_server.ts";
import type {SshServerOptions} from "./ssh_server.ts";
import type {Suite} from "./suite.ts";
import {runEveryStep, runEveryStepAtOnce} from "./utility.ts";

const defaultHomeName = "home";
const firstStartName = "first-start";

/** What the application writes on its first start. It is the same on every home, so one first start finds it. */
let firstStartConfiguration: Promise<Configuration> | null = null;

/** What the suite hands to the fixture of a test. */
export interface FixtureContext<SuiteType extends Suite = Suite> {
    suite: SuiteType;
    testName: string;
    /** A directory of the test alone, empty. */
    directory: string;
}

export class Fixture<SuiteType extends Suite = Suite> {
    /** The suite the test belongs to. */
    readonly suite: SuiteType;
    readonly testName: string;
    /** A directory of the test alone, empty when the setup starts. It stays after the test. */
    readonly directory: string;
    private readonly startedApplications: Application[] = [];
    private readonly startedSshServers: SshServer[] = [];
    private readonly startedFtpServers: FtpServer[] = [];
    private readonly startedRelays: Relay[] = [];
    private readonly startedProxyServers: ProxyServer[] = [];
    private readonly createdNetworks: IsolatedNetwork[] = [];
    private finished = false;

    constructor(context: FixtureContext<SuiteType>) {
        this.suite = context.suite;
        this.testName = context.testName;
        this.directory = context.directory;
    }

    /** Override to create the state the test needs. */
    async setup(): Promise<void> {}

    /** Override to undo the setup. Runs also when the setup or the test failed, so it must cope with a partial setup. */
    async teardown(): Promise<void> {}

    /** Creates an empty home directory. */
    createHome(name: string = defaultHomeName): Home {
        const directory = path.join(this.directory, "homes", fileNameOf(name));
        if (fs.existsSync(directory))
            throw new Error(`test "${this.testName}" has a home named "${name}" already`);
        return Home.create(directory);
    }

    /**
     * Creates a home that has a configuration: the one the application writes on its first start, with the changes
     * of the test. No application has run on the home itself: the first start runs once for all tests of a file, on
     * a home of its own in the directory of the test that asks first.
     *
     *   const home = await fixture.createConfiguredHome((configuration) => {
     *       skipOnboarding(configuration);
     *       configuration.sessions["workstation"] = shellSession();
     *   });
     *
     * @param change Gets the configuration to change and the home it belongs to.
     */
    async createConfiguredHome(
        change: (configuration: Configuration, home: Home) => void,
        name: string = defaultHomeName,
    ): Promise<Home> {
        const configuration = structuredClone(await this.configurationOfFirstStart());
        const home = this.createHome(name);
        change(configuration, home);
        home.writeConfiguration(configuration);
        return home;
    }

    /** A first start that failed is tried again by the next one who asks. */
    private configurationOfFirstStart(): Promise<Configuration> {
        firstStartConfiguration ??= this.runFirstStart().catch((error: unknown) => {
            firstStartConfiguration = null;
            throw error;
        });
        return firstStartConfiguration;
    }

    private async runFirstStart(): Promise<Configuration> {
        const home = this.createHome(firstStartName);
        const application = await this.startApplication({home, name: firstStartName});
        await application.stop();
        return home.readConfiguration();
    }

    /**
     * Starts an application and resolves once its frontend finished its setup. A test may start any number of
     * them, also several on one home. What still runs after the teardown is stopped then.
     */
    async startApplication(options: ApplicationOptions): Promise<Application> {
        this.refuseWhenFinished();
        const name = this.unusedName(options.name ?? `${defaultApplicationName}-${this.startedApplications.length + 1}`);
        const outputFile = options.outputFile ?? path.join(this.directory, "applications", `${fileNameOf(name)}.log`);
        const application = new Application({...options, name, outputFile});
        this.startedApplications.push(application);
        await application.start();
        return application;
    }

    /**
     * Starts an OpenSSH server in a docker container of its own and resolves once it greets. What still runs after
     * the teardown is stopped then.
     */
    startSshServer(options: Partial<SshServerOptions> = {}): Promise<SshServer> {
        const name = options.name ?? `${defaultSshServerName}-${this.startedSshServers.length + 1}`;
        return this.startContainerServer(this.startedSshServers, name, (name) => {
            const directory = options.directory ?? path.join(this.directory, "ssh-servers", fileNameOf(name));
            return new SshServer({...options, name, directory});
        });
    }

    /**
     * Starts an FTP server of the kind in a docker container of its own and resolves once it greets. What still runs
     * after the teardown is stopped then.
     */
    startFtpServer(options: FtpServerOptions): Promise<FtpServer> {
        const name = options.name ?? `${defaultFtpServerName}-${this.startedFtpServers.length + 1}`;
        return this.startContainerServer(this.startedFtpServers, name, (name) => new FtpServer({...options, name}));
    }

    /**
     * Creates docker networks for servers that the host reaches only through a proxy: a server started on it is
     * there alone, a proxy started for it also has a port on the loopback interface. Each server checks at its start
     * that the host does not reach it. The networks are removed after the test.
     */
    async createIsolatedNetwork(): Promise<IsolatedNetwork> {
        this.refuseWhenFinished();
        // Kept before it exists: a test that ends during the creation still gets it removed.
        const network = new IsolatedNetwork();
        this.createdNetworks.push(network);
        await network.create();
        return network;
    }

    /**
     * Starts a proxy of the kind for the servers of an isolated network and resolves once it answers. What still
     * runs after the teardown is stopped then.
     */
    startProxyServer(options: ProxyServerOptions): Promise<ProxyServer> {
        const name = options.name ?? `${defaultProxyServerName}-${this.startedProxyServers.length + 1}`;
        return this.startContainerServer(this.startedProxyServers, name, (name) => new ProxyServer({...options, name}));
    }

    /**
     * Starts a relay in front of a server of the test: an address of its own that passes everything on to the
     * server until the test holds it back or drops it. What still runs after the teardown is stopped then.
     */
    async startRelay(target: RelayTarget, options: Partial<Omit<RelayOptions, "target">> = {}): Promise<Relay> {
        this.refuseWhenFinished();
        const name = this.unusedName(options.name ?? `${defaultRelayName}-${this.startedRelays.length + 1}`);
        const relay = new Relay({target, name});
        this.startedRelays.push(relay);
        await relay.start();
        return relay;
    }

    /** Every application the test started, running or not. */
    get applications(): readonly Application[] {
        return this.startedApplications;
    }

    /** Every SSH server the test started, running or not. */
    get sshServers(): readonly SshServer[] {
        return this.startedSshServers;
    }

    /** Every FTP server the test started, running or not. */
    get ftpServers(): readonly FtpServer[] {
        return this.startedFtpServers;
    }

    /** Every relay the test started, running or not. */
    get relays(): readonly Relay[] {
        return this.startedRelays;
    }

    /** Every proxy the test started, running or not. */
    get proxyServers(): readonly ProxyServer[] {
        return this.startedProxyServers;
    }

    /**
     * Stops every application, relay, proxy and server that still runs: the applications first, then the relays and
     * the proxies and servers they may be connected to. Each kind stops at the same time, so the slowest one sets how long it takes,
     * not their number.
     */
    async stopEverything(): Promise<void> {
        await this.stopEach((started) => started.stop());
    }

    /**
     * Throws when an application of the test broke: its frontend threw, its renderer or the application itself
     * crashed. The suite calls it after the test body, so a test fails on a crash it did not look for.
     */
    refuseBrokenApplications(): void {
        const broken = this.startedApplications.flatMap((application) =>
            application.breakages.map((breakage) => `${application.name}: ${breakage}`),
        );
        if (broken.length > 0)
            throw new Error(`an application of test "${this.testName}" broke\n${broken.join("\n")}`);
    }

    /**
     * Ends the test for the fixture: stops everything for good and refuses to start anything from then on. The
     * suite calls it after teardown(). A test that ran into its timeout is not interrupted, so this is what ends it:
     * the start it waits for fails and it gets no further one, also not from an application or server it holds. The
     * networks go last, once nothing is on them.
     */
    async finish(): Promise<void> {
        this.finished = true;
        await runEveryStep([
            () => this.stopEach((started) => started.stopForGood()),
            () => runEveryStepAtOnce(this.createdNetworks.map((network) => () => network.remove())),
        ]);
    }

    private async stopEach(stop: (started: Application | Relay | ContainerServer) => Promise<void>): Promise<void> {
        const servers = [...this.startedSshServers, ...this.startedFtpServers, ...this.startedProxyServers];
        await runEveryStep([
            () => runEveryStepAtOnce(this.startedApplications.map((application) => () => stop(application))),
            () => runEveryStepAtOnce(this.startedRelays.map((relay) => () => stop(relay))),
            () => runEveryStepAtOnce(servers.map((server) => () => stop(server))),
        ]);
    }

    /** Creates the server under a name no other started thing has, keeps it in the list and starts it. */
    private async startContainerServer<Server extends ContainerServer>(
        started: Server[],
        name: string,
        create: (name: string) => Server,
    ): Promise<Server> {
        this.refuseWhenFinished();
        const server = create(this.unusedName(name));
        started.push(server);
        await server.start();
        return server;
    }

    private refuseWhenFinished(): void {
        if (this.finished)
            throw new Error(`test "${this.testName}" is over, it cannot start anything any more`);
    }

    private unusedName(name: string): string {
        const started = [
            ...this.startedApplications,
            ...this.startedRelays,
            ...this.startedSshServers,
            ...this.startedFtpServers,
            ...this.startedProxyServers,
        ];
        // Names that differ only in the forms below would share a file or a host name on an isolated network.
        const same = (one: string): boolean =>
            one === name || fileNameOf(one) === fileNameOf(name) || hostNameOf(one) === hostNameOf(name);
        const taken = started.find((one) => same(one.name));
        if (taken !== undefined)
            throw new Error(`test "${this.testName}" has started something named "${taken.name}" already, too close to "${name}"`);
        return name;
    }
}
