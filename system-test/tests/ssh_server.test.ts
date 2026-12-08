import assert from "node:assert/strict";
import {execFile} from "node:child_process";
import {promisify} from "node:util";
import {Fixture, Suite} from "../framework/index.ts";
import type {SshServer} from "../framework/index.ts";

const execute = promisify(execFile);
/** Nothing of the user's SSH configuration, known hosts or agent takes part. */
const isolatedClientOptions = ["-F", "/dev/null", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none"];
const unattendedOptions = ["-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null"];

/** Runs a command on the server with OpenSSH's client and the key of the test. */
async function runOver(server: SshServer, command: string): Promise<string> {
    const {stdout} = await execute("ssh", [
        ...isolatedClientOptions,
        ...unattendedOptions,
        "-o",
        "LogLevel=ERROR",
        "-i",
        server.privateKeyFile,
        "-p",
        String(server.port),
        `${server.user}@${server.host}`,
        command,
    ]);
    return stdout.trim();
}

/** The lines a login shell on the server prints until it ends, as a terminal would show them: the greeting first. */
async function loginShellLinesOf(server: SshServer): Promise<string[]> {
    const {stdout} = await execute("ssh", [
        ...isolatedClientOptions,
        ...unattendedOptions,
        "-o",
        "LogLevel=ERROR",
        "-tt",
        "-i",
        server.privateKeyFile,
        "-p",
        String(server.port),
        `${server.user}@${server.host}`,
    ]);
    return stdout.trim().split(/\r?\n/);
}

/** The host keys the server shows to a client. */
async function hostKeysOf(server: SshServer): Promise<string> {
    return (await server.knownHostsLines()).replaceAll(`[${server.host}]:${server.port} `, "").trim();
}

/** One SSH server of the test alone. */
class StartedSshServer extends Fixture {
    server!: SshServer;

    override async setup(): Promise<void> {
        this.server = await this.startSshServer();
    }
}

new Suite("SSH server").define((suite) => {
    suite.test(StartedSshServer, "the key of the test logs in", async (fixture) => {
        assert.equal(await runOver(fixture.server, "whoami"), fixture.server.user);
    });

    suite.test(StartedSshServer, "the server of a finished test cannot start again", async (fixture) => {
        await fixture.finish();
        await assert.rejects(fixture.server.start(), /stopped for good/);
    });

    suite.test(Fixture, "a login shell runs the login script of the test, a command does not", async (fixture) => {
        const server = await fixture.startSshServer({loginScript: "echo from the login script; exit"});
        assert.equal((await loginShellLinesOf(server)).at(-1), "from the login script");
        assert.equal(await runOver(server, "whoami"), server.user);
    });

    suite.test(Fixture, "two servers run at the same time with host keys of their own", async (fixture) => {
        const first = await fixture.startSshServer({name: "first"});
        const second = await fixture.startSshServer({name: "second"});
        assert.notEqual(first.port, second.port);
        assert.notEqual(await hostKeysOf(first), await hostKeysOf(second));
    });
});
