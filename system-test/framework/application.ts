// One running instance of the real application: the native backend with its webview, on a home directory that the
// test chose. A test may run any number of them, also on the same home. A test controls it through its parts:
// settings, sessionConfigurations, layouts, sessions.
import {spawn} from "node:child_process";
import type {ChildProcess} from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import {defaultStopGracePeriodMilliseconds, resolveApplicationOptions} from "./application_options.ts";
import type {ApplicationOptions, ResolvedApplicationOptions, StopOptions} from "./application_options.ts";
import {Layouts} from "./controls/layouts.ts";
import {SessionConfigurations} from "./controls/session_configurations.ts";
import {Sessions} from "./controls/sessions.ts";
import {Settings} from "./controls/settings.ts";
import {devToolsAddress} from "./devtools_connection.ts";
import type {Home} from "./home.ts";
import {byTestId, defaultPageTimeoutMilliseconds, Page} from "./page.ts";
import {atProcessExit} from "./process_exit.ts";
import type {WaitOptions} from "./page.ts";
import type {Session} from "./controls/sessions.ts";
import {listensOn, sleep, TimeoutError} from "./utility.ts";

const devToolsArgument = "--enable-dev-tools";
const devToolsPortVariable = "NUI_CEF_REMOTE_DEBUGGING_PORT";
/** Lets Chromium bind a free port. A port that is chosen for it can be taken by something else before it binds it. */
const anyPort = "0";
/** Chromium tells with this line which port it bound. */
const devToolsPortPattern = /^DevTools listening on ws:\/\/\S+:(\d+)\//m;
const chromiumArgumentsVariable = "NUI_CEF_ARGUMENTS";
const headlessSwitch = "--ozone-platform=headless";
const screenSizeSwitch = "--ozone-override-screen-size";
const locale = "en_US.UTF-8";
/** The language list, the SSH agent and the proxies of whoever runs the tests must not reach a test. */
const removedVariables = [
    "LANGUAGE", "SSH_AUTH_SOCK", "all_proxy", "ALL_PROXY", "ftp_proxy", "FTP_PROXY", "no_proxy", "NO_PROXY",
];
/** The frontend logs this once it is usable. */
const setupCompleteLine = "Setup is complete";
const readinessPollMilliseconds = 10;
const outputPollMilliseconds = 10;
const failureOutputLines = 30;
/** The log has the request that spawns a shell with the environment of whoever runs the tests, secrets included. */
const shellEnvironmentPattern = /"env":\{.*$/;
const leftOutEnvironment = '"env":{...';
/** The signals of a process that ended because it broke, not because it was told to. */
const crashSignals = ["SIGSEGV", "SIGABRT", "SIGBUS", "SIGILL", "SIGFPE", "SIGTRAP"];
/** An element only the test build of the frontend marks, see NUI_SFTP_TEST_INJECTIONS. */
const testBuildMarker = byTestId("toolbar");

/** The exit code, or the name of the signal that ended the process. */
export type ExitStatus = number | string;

const runningApplications = new Set<Application>();

/** What a file holds from an offset on, nothing while it does not exist. */
function readFrom(file: string, offset: number): Buffer {
    if (!fs.existsSync(file))
        return Buffer.alloc(0);
    const descriptor = fs.openSync(file, "r");
    try {
        const buffer = Buffer.alloc(Math.max(0, fs.fstatSync(descriptor).size - offset));
        return buffer.subarray(0, fs.readSync(descriptor, buffer, 0, buffer.length, offset));
    } finally {
        fs.closeSync(descriptor);
    }
}

atProcessExit(() => {
    for (const application of runningApplications)
        application.kill();
});

export class Application {
    readonly home: Home;
    readonly name: string;
    /** Stdout and stderr of every start of this application. */
    readonly outputFile: string;
    /** The settings overlay. */
    readonly settings = new Settings(this);
    /** The servers and local shells of the settings, as the toolbar offers them. */
    readonly sessionConfigurations = new SessionConfigurations(this);
    /** The saved layouts of the type of the selected session configuration, as the toolbar offers them. */
    readonly layouts = new Layouts(this);
    /** The sessions that are open. */
    readonly sessions = new Sessions(this);
    private readonly options: ResolvedApplicationOptions;
    private process: ChildProcess | null = null;
    private exited: Promise<ExitStatus> | null = null;
    private exitStatus: ExitStatus | null = null;
    private port: number | null = null;
    private connectedPage: Page | null = null;
    private outputStart = 0;
    /** Up to where the output of this start was searched for the line of the finished setup. */
    private outputSearched = 0;
    private stoppedForGood = false;
    private startupDuration: number | null = null;
    /** What broke in the pages of earlier starts. */
    private readonly earlierPageBreakages: string[] = [];
    private readonly processCrashes: string[] = [];
    private breakagesTaken = 0;

    /** Creates an application and starts it. */
    static async start(options: ApplicationOptions): Promise<Application> {
        const application = new Application(options);
        await application.start();
        return application;
    }

    constructor(options: ApplicationOptions) {
        this.options = resolveApplicationOptions(options);
        this.home = this.options.home;
        this.name = this.options.name;
        this.outputFile = this.options.outputFile;
    }

    /** Starts the process and resolves once the frontend finished its setup and its page can be controlled. */
    async start(): Promise<void> {
        if (this.stoppedForGood)
            throw new Error(`${this.name} was stopped for good, it cannot start again`);
        if (this.running)
            throw new Error(`${this.name} is running already`);
        // An application that ended on its own was never stopped.
        this.release();
        const startedAt = performance.now();
        this.spawnProcess();
        try {
            this.port = await this.waitUntilReady();
            this.refuseForeignDevToolsPort();
            this.connectedPage = await this.connectPage(startedAt + this.options.startupTimeoutMilliseconds - performance.now());
        } catch (error) {
            await this.stop();
            throw error;
        }
        this.startupDuration = Math.round(performance.now() - startedAt);
    }

    /**
     * Connects to the selected session configuration with the toolbar and resolves the session once it is open.
     * Rejects when it does not open in time, with the dialogs that are open then.
     */
    connect(options: WaitOptions = {}): Promise<Session> {
        return this.sessions.connect(options);
    }

    /** Ends the application with SIGTERM. Its process group is killed when it outlives the grace period. */
    async stop({gracePeriodMilliseconds = defaultStopGracePeriodMilliseconds}: StopOptions = {}): Promise<void> {
        if (this.process === null)
            return;
        this.closePage();
        if (this.running) {
            this.process.kill("SIGTERM");
            const timer = setTimeout(() => this.kill(), gracePeriodMilliseconds);
            await this.exited;
            clearTimeout(timer);
        }
        this.release();
    }

    /** Stops the application and lets it start no more. A fixture does that with its applications when its test is over. */
    async stopForGood(stopOptions: StopOptions = {}): Promise<void> {
        this.stoppedForGood = true;
        await this.stop(stopOptions);
    }

    /** Stops the application and starts it again on the same home. */
    async restart(stopOptions: StopOptions = {}): Promise<void> {
        await this.stop(stopOptions);
        await this.start();
    }

    /**
     * Closes the window through CDP Page.close, which asks about unsaved documents first. Unlike the close button, the
     * page's beforeunload and pagehide already ran then. Resolves once the request was made; waitForExit() tells whether
     * the application ended.
     */
    requestClose(): Promise<void> {
        return this.page.requestClose();
    }

    /**
     * Runs an action that ends the application and resolves how the process ended. The page can go away before it
     * answered the action's last command, a closed connection is no failure of the action then.
     */
    async exitThrough(action: () => Promise<unknown>): Promise<ExitStatus> {
        try {
            await action();
        } catch (error) {
            if (!this.page.disconnected)
                throw error;
        }
        return this.waitForExit();
    }

    /** Kills the process group at once. */
    kill(): void {
        if (this.process?.pid === undefined)
            return;
        try {
            process.kill(-this.process.pid, "SIGKILL");
        } catch {
            // Gone already.
        }
    }

    /** Resolves how the process ended, once it has. */
    waitForExit(): Promise<ExitStatus> {
        if (this.exited === null)
            throw new Error(`${this.name} was never started`);
        return this.exited;
    }

    get running(): boolean {
        return this.process !== null && this.exitStatus === null;
    }

    get processId(): number {
        if (this.process?.pid === undefined)
            throw new Error(`${this.name} is not running`);
        return this.process.pid;
    }

    /** The page of the application, for what its parts do not cover yet. */
    get page(): Page {
        if (this.connectedPage === null)
            throw new Error(`${this.name} is not running`);
        return this.connectedPage;
    }

    /** Whether the frontend is a test build, which marks its elements for the tests. */
    hasTestInjections(): Promise<boolean> {
        return this.page.element(testBuildMarker).exists();
    }

    /** The DevTools protocol port that Chromium picked, bound to the loopback interface. */
    get devToolsPort(): number {
        if (this.port === null)
            throw new Error(`${this.name} is not running`);
        return this.port;
    }

    /**
     * What broke in this application over all its starts without anyone asking for it: what its frontend threw and
     * nothing caught, a crash of its renderer process, a crash of the application process itself. Empty while all
     * is well, and a test whose applications have something here fails, see Fixture.refuseBrokenApplications().
     */
    get breakages(): string[] {
        return [...this.earlierPageBreakages, ...this.pageBreakages(), ...this.processCrashes].slice(this.breakagesTaken);
    }

    /** The breakages so far, which are forgotten with this: for a test that breaks the application on purpose. */
    takeBreakages(): string[] {
        const taken = this.breakages;
        this.breakagesTaken += taken.length;
        return taken;
    }

    /** Milliseconds from the spawn to the finished frontend setup of the last start. */
    get startupMilliseconds(): number {
        if (this.startupDuration === null)
            throw new Error(`${this.name} never finished a start`);
        return this.startupDuration;
    }

    /** What the process wrote since its last start. */
    output(): string {
        return readFrom(this.outputFile, this.outputStart).toString("utf8");
    }

    /** The last lines the process wrote since its last start, without the environments of its shells. */
    outputTail(lines: number): string {
        const tail = this.output().trimEnd().split("\n").slice(-lines);
        return tail.map((line) => line.replace(shellEnvironmentPattern, leftOutEnvironment)).join("\n");
    }

    /** Waits until the process wrote the text, or something the pattern matches, since its last start. */
    async waitForOutput(text: string | RegExp, options: WaitOptions = {}): Promise<void> {
        const timeoutMilliseconds = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const deadline = Date.now() + timeoutMilliseconds;
        const isWritten = () => (typeof text === "string" ? this.output().includes(text) : text.test(this.output()));
        let written = isWritten();
        while (!written && Date.now() < deadline) {
            await sleep(outputPollMilliseconds);
            written = isWritten();
        }
        if (!written)
            throw new TimeoutError(`${this.name} did not write "${text}" within ${timeoutMilliseconds} ms`);
    }

    private pageBreakages(): string[] {
        const page = this.connectedPage;
        if (page === null)
            return [];
        const thrown = page.uncaughtErrors.map((error) => `its frontend threw: ${error}`);
        return page.crashed ? [...thrown, "the renderer process of its page crashed"] : thrown;
    }

    private closePage(): void {
        this.earlierPageBreakages.push(...this.pageBreakages());
        this.connectedPage?.close();
        this.connectedPage = null;
    }

    /** Lets go of a process that has ended: its page and whatever of its process group outlived it, such as a Chromium helper. */
    private release(): void {
        this.closePage();
        this.kill();
        this.process = null;
        this.port = null;
    }

    /**
     * Chromium falls back to the IPv6 loopback address when it cannot bind the IPv4 one. Whatever answers on the
     * IPv4 one is not the page of this application then.
     */
    private refuseForeignDevToolsPort(): void {
        if (!listensOn(this.processId, devToolsAddress, this.devToolsPort))
            throw new Error(`${this.name} does not listen on ${devToolsAddress}:${this.devToolsPort}, something else has its DevTools port there`);
    }

    private commandLine(): string[] {
        return [devToolsArgument, ...this.options.arguments];
    }

    private chromiumSwitches(): string[] {
        if (this.options.windowed)
            return [];
        const {width, height} = this.options.viewport;
        return [headlessSwitch, `${screenSizeSwitch}=${width},${height}`];
    }

    private environment(): NodeJS.ProcessEnv {
        const inherited: NodeJS.ProcessEnv = {...process.env};
        for (const variable of removedVariables)
            delete inherited[variable];
        return {
            ...inherited,
            LANG: locale,
            LC_ALL: locale,
            ...this.home.environment(),
            [devToolsPortVariable]: anyPort,
            [chromiumArgumentsVariable]: this.chromiumSwitches().join(" "),
            ...this.options.environment,
        };
    }

    private spawnProcess(): void {
        fs.mkdirSync(path.dirname(this.outputFile), {recursive: true});
        const output = fs.openSync(this.outputFile, "a");
        this.outputStart = fs.fstatSync(output).size;
        this.outputSearched = this.outputStart;
        this.exitStatus = null;
        // detached: a process group of its own, so the Chromium helpers can be ended with the application.
        const child = spawn(this.options.executable, this.commandLine(), {
            cwd: this.home.directory,
            env: this.environment(),
            detached: true,
            stdio: ["ignore", output, output],
        });
        fs.closeSync(output);
        this.process = child;
        runningApplications.add(this);
        this.exited = new Promise((resolve) => {
            const finish = (status: ExitStatus): void => {
                this.exitStatus = status;
                if (crashSignals.includes(String(status)))
                    this.processCrashes.push(`its process crashed with ${status}`);
                runningApplications.delete(this);
                resolve(status);
            };
            child.once("exit", (code, signal) => finish(code ?? signal ?? "unknown"));
            child.once("error", (error) => finish(error.message));
        });
    }

    /** Reads only what the process wrote since the last call. */
    private setupComplete(): boolean {
        const unread = readFrom(this.outputFile, this.outputSearched);
        // The line may arrive in two parts, so its possible beginning is read again next time.
        this.outputSearched += Math.max(0, unread.length - (setupCompleteLine.length - 1));
        return unread.includes(setupCompleteLine);
    }

    private pickedDevToolsPort(): number | null {
        const port = devToolsPortPattern.exec(this.output())?.[1];
        return port === undefined ? null : Number(port);
    }

    /** Resolves the DevTools port once the setup is finished and Chromium told the port. */
    private async waitUntilReady(): Promise<number> {
        const deadline = Date.now() + this.options.startupTimeoutMilliseconds;
        let setupDone = this.setupComplete();
        let port = this.pickedDevToolsPort();
        while ((!setupDone || port === null) && this.running && Date.now() < deadline) {
            await sleep(readinessPollMilliseconds);
            setupDone ||= this.setupComplete();
            port ??= this.pickedDevToolsPort();
        }
        if (!setupDone)
            throw this.startupFailure("finish its setup");
        if (port === null)
            throw this.startupFailure("tell its DevTools port");
        return port;
    }

    private connectPage(timeoutMilliseconds: number): Promise<Page> {
        return Page.connect({port: this.devToolsPort, timeoutMilliseconds, isAlive: () => this.running});
    }

    private startupFailure(missing: string): Error {
        const output = `its output:\n${this.outputTail(failureOutputLines)}`;
        if (this.running)
            return new TimeoutError(`${this.name} did not ${missing} within ${this.options.startupTimeoutMilliseconds} ms, ${output}`);
        return new Error(`${this.name} ended with ${this.exitStatus} during its start, ${output}`);
    }
}
