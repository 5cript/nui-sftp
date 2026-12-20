import assert from "node:assert/strict";
import {Fixture, shellSession, skipOnboarding, sshSession, Suite, trustHostKeys} from "../framework/index.ts";
import type {Application, SshServer} from "../framework/index.ts";

const sessionName = "counting";
/** Counts without end, one number per line. */
const countingCommand = "seq 1 1000000000";
/** A page that shows output without end answers late. */
const busyPageOptions = {timeoutMilliseconds: 15_000};
/** Numbered lines checked before the test looks at what the terminal got, about 16 MB. */
const countedLinesToWaitFor = 2_000_000;
const countingWaitOptions = {timeoutMilliseconds: 40_000};
/** Far below the 50 MB xterm refuses output at, far above the output the backend lets wait unacknowledged. */
const largestTolerableBacklog = 8 * 1024 * 1024;
/** A backend call answered later than this waited behind output. */
const responsiveAnswerMilliseconds = 2_000;
/**
 * Watches the terminals the page creates from now on: the numbered lines of a counting shell must reach them complete
 * and in order, nothing may be refused, and the output waiting in a terminal is measured.
 */
const watchCountedOutput = `(() => {
    const watch = {lines: 0, mismatches: 0, firstMismatch: null, refused: 0, largestBacklog: 0, next: 0, partial: ""};
    globalThis.__countedOutput = watch;
    const take = (line) => {
        if (watch.next === 0) {
            if (line === "1")
                watch.next = 2, watch.lines = 1;
            return;
        }
        if (line !== String(watch.next)) {
            ++watch.mismatches;
            watch.firstMismatch ??= {expected: watch.next, line};
            watch.next = Number(line) + 1;
            return;
        }
        ++watch.next;
        ++watch.lines;
    };
    const set = globalThis.terminalUtility.set;
    globalThis.terminalUtility.set = (id, terminal, addons) => {
        const write = terminal.write.bind(terminal);
        terminal.write = (data, callback) => {
            const lines = (watch.partial + data).split("\\n");
            watch.partial = lines.pop();
            for (const line of lines)
                take(line.replace(/\\r$/, ""));
            try {
                write(data, callback);
            } catch (error) {
                ++watch.refused;
                throw error;
            }
            watch.largestBacklog = Math.max(watch.largestBacklog, terminal._core._writeBuffer._pendingData);
        };
        set(id, terminal, addons);
    };
})()`;
/** How long the backend takes to answer a call from the page, in milliseconds. */
const backendAnswerTime = `new Promise((resolve) => {
    const start = performance.now();
    globalThis.nui_rpc.frontend.__answerTime = () => resolve(performance.now() - start);
    globalThis.nui_rpc.backend["Main::getVersion"]("__answerTime");
})`;

/** One application with a session on an SSH server whose login shell counts. */
class ApplicationWithCountingServer extends Fixture {
    server!: SshServer;
    application!: Application;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer({loginScript: countingCommand});
        const home = await this.createConfiguredHome((configuration, home) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = sshSession(home, this.server);
        });
        await trustHostKeys(home, this.server);
        this.application = await this.startApplication({home});
        await this.application.sessionConfigurations.select(sessionName);
    }
}

/** One application with a local shell that counts. */
class ApplicationWithCountingShell extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = shellSession({command: "/bin/sh", arguments: ["-c", countingCommand]});
        });
        this.application = await this.startApplication({home});
        await this.application.sessionConfigurations.select(sessionName);
    }
}

/**
 * Connects with the counting output watched, waits for its lines and checks that none got lost, nothing piled up in
 * xterm and the backend still answers at once.
 */
async function assertCountingArrivesWhole(application: Application): Promise<void> {
    await application.page.evaluate(watchCountedOutput);
    const session = await application.connect();
    await session.terminals(busyPageOptions);

    await application.page.waitFor(
        `globalThis.__countedOutput.lines >= ${countedLinesToWaitFor}`,
        `${countedLinesToWaitFor} counted lines`,
        countingWaitOptions,
    );
    const answerTime = await application.page.evaluate<number>(backendAnswerTime);

    const watch = await application.page.evaluate<{
        mismatches: number;
        firstMismatch: unknown;
        refused: number;
        largestBacklog: number;
    }>("globalThis.__countedOutput");
    assert.equal(watch.mismatches, 0, `lines got lost or reordered: ${JSON.stringify(watch.firstMismatch)}`);
    assert.equal(watch.refused, 0);
    assert.ok(watch.largestBacklog < largestTolerableBacklog, `${watch.largestBacklog} characters waited in xterm`);
    assert.ok(answerTime < responsiveAnswerMilliseconds, `the backend answered after ${answerTime} ms`);
    assert.doesNotMatch(application.output(), /dropped output it could not keep up with/);
}

new Suite("Terminal output").define((suite) => {
    suite.test(ApplicationWithCountingServer, "a server shell that prints without end loses no output and leaves the page responsive", async (fixture) => {
        await assertCountingArrivesWhole(fixture.application);
    });

    suite.test(ApplicationWithCountingShell, "a local shell that prints without end loses no output and leaves the page responsive", async (fixture) => {
        await assertCountingArrivesWhole(fixture.application);
    });
});
