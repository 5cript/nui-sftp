// Docker networks of one test for servers that the host reaches only through a proxy. The servers are on an internal
// network whose bridge has no address of the host (inhibit_ipv4): the host has no route of its own to them, its
// packets for them go to its default gateway. A proxy is on that network and on a second, ordinary one, where its port
// is published on the loopback interface.
import {execFile, spawnSync} from "node:child_process";
import {randomUUID} from "node:crypto";
import net from "node:net";
import {promisify} from "node:util";
import {containerLabel, processEnd} from "./container.ts";
import {atProcessExit} from "./process_exit.ts";
import {sleep, sleepSync} from "./utility.ts";

const dockerCommand = "docker";
/**
 * A container on the network answers the host within a millisecond. Without a route of its own the host sends to its
 * default gateway, where the connection waits for nothing.
 */
const reachAttemptMilliseconds = 250;
/** A container whose start was under way may join the network while it is removed. */
const removalAttempts = 5;
const removalRetryMilliseconds = 200;
const removalPollMilliseconds = 50;
/** How long docker may take to create a network after the command that asked for it was ended. */
const lateNetworkMilliseconds = 2_000;

const execute = promisify(execFile);

/** By name, from before docker is asked to create them. */
const existingNetworks = new Set<string>();
/** Those docker is still asked to create. Whether docker created them is open. */
const creatingNetworks = new Set<string>();

/** Removes the networks that exist and returns their names, without waiting for anything. */
function removeAtOnce(names: Iterable<string>): string[] {
    const {stdout} = spawnSync(dockerCommand, ["network", "rm", "--force", ...names], {encoding: "utf8"});
    return (stdout ?? "").split("\n").filter((name) => name !== "");
}

// Imported after container.ts, so the containers are gone when this cleanup runs.
atProcessExit(() => {
    if (existingNetworks.size === 0)
        return;
    const removed = removeAtOnce(existingNetworks);
    // docker may have created a network for a command that was ended just now. It shows by being removed.
    const awaited = new Set([...creatingNetworks].filter((name) => !removed.includes(name)));
    const deadline = Date.now() + lateNetworkMilliseconds;
    while (awaited.size > 0 && Date.now() < deadline) {
        sleepSync(removalPollMilliseconds);
        for (const name of removeAtOnce(awaited))
            awaited.delete(name);
    }
});

async function docker(...commandLine: string[]): Promise<string> {
    try {
        const {stdout} = await execute(dockerCommand, commandLine, {signal: processEnd.signal});
        return stdout.trim();
    } catch (error) {
        const reason = (error as {stderr?: string}).stderr?.trim() || (error as Error).message;
        throw new Error(`docker ${commandLine.slice(0, 2).join(" ")} failed: ${reason}`);
    }
}

/**
 * Resolves whether a connection from the host to the address completes. Only a completed one counts: the server
 * listens at that moment, so every path to it completes, and a refusal comes from something else on the way, such as a
 * firewall behind the default gateway.
 */
export function reachesFromHost(host: string, port: number): Promise<boolean> {
    return new Promise((resolve) => {
        const socket = net.connect({host, port});
        const finish = (reached: boolean): void => {
            socket.destroy();
            resolve(reached);
        };
        socket.setTimeout(reachAttemptMilliseconds, () => finish(false));
        socket.once("connect", () => finish(true));
        socket.once("error", () => finish(false));
    });
}

export class IsolatedNetwork {
    /** The internal network of the servers. */
    readonly name: string;
    /** The network where a proxy publishes its port. */
    readonly outsideName: string;
    private creation: Promise<void> | null = null;
    private removed = false;

    /** Names the networks. create() makes them. */
    constructor() {
        this.name = `${containerLabel}-${randomUUID()}`;
        this.outsideName = `${this.name}-outside`;
    }

    /** Creates both networks. One that fails leaves none behind. */
    create(): Promise<void> {
        this.creation ??= this.createBoth();
        return this.creation;
    }

    /**
     * Throws when the host reaches the address directly, so a test that passes through a proxy cannot pass without
     * it.
     */
    async refuseReachFromHost(what: string, address: {host: string; port: number}): Promise<void> {
        if (await reachesFromHost(address.host, address.port))
            throw new Error(`the host reaches ${what} at ${address.host}:${address.port}, past the proxies of the network`);
    }

    /**
     * Removes both networks once a creation under way settled, with the containers still on them: those of a start
     * that was under way when the test ended.
     */
    async remove(): Promise<void> {
        await this.creation?.catch(() => {});
        await this.removeBoth();
    }

    private async createBoth(): Promise<void> {
        const label = ["--label", containerLabel];
        for (const name of [this.name, this.outsideName]) {
            existingNetworks.add(name);
            creatingNetworks.add(name);
        }
        try {
            await docker("network", "create", ...label, "--internal", "--opt", "com.docker.network.bridge.inhibit_ipv4=true", this.name);
            await docker("network", "create", ...label, this.outsideName);
        } catch (error) {
            await this.removeBoth();
            throw error;
        } finally {
            creatingNetworks.delete(this.name);
            creatingNetworks.delete(this.outsideName);
        }
    }

    private async removeBoth(): Promise<void> {
        let attempt = 1;
        let removal = await this.tryRemoval();
        while (removal !== null && attempt < removalAttempts) {
            await sleep(removalRetryMilliseconds);
            attempt += 1;
            removal = await this.tryRemoval();
        }
        if (removal !== null)
            throw removal;
    }

    /** Resolves null once both networks are gone, else why they are not. */
    private async tryRemoval(): Promise<Error | null> {
        if (this.removed)
            return null;
        try {
            for (const network of [this.name, this.outsideName]) {
                const containers = await docker("ps", "--all", "--quiet", "--filter", `label=${containerLabel}`, "--filter", `network=${network}`);
                if (containers !== "")
                    await docker("rm", "--force", "--volumes", ...containers.split("\n"));
            }
            await docker("network", "rm", "--force", this.name, this.outsideName);
        } catch (error) {
            return error as Error;
        }
        this.removed = true;
        existingNetworks.delete(this.name);
        existingNetworks.delete(this.outsideName);
        return null;
    }
}
