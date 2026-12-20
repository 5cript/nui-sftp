// Docker networks of one test for servers that the host reaches only through a proxy. The servers are on an internal
// network whose bridge has no address of the host (inhibit_ipv4), so the host has no route to them. A proxy is on that
// network and on a second, ordinary one, where its port is published on the loopback interface.
import {execFile, spawnSync} from "node:child_process";
import {randomUUID} from "node:crypto";
import net from "node:net";
import {promisify} from "node:util";
import {containerLabel} from "./container.ts";
import {atProcessExit} from "./process_exit.ts";

const dockerCommand = "docker";
/**
 * A container on the network answers the host within a millisecond. Without a route the host sends to its default
 * gateway, where the connection waits for nothing.
 */
const reachAttemptMilliseconds = 250;
/** The host is not the one that rejects: something on the way answered. */
const unreachableCodes = new Set(["EHOSTUNREACH", "ENETUNREACH", "EHOSTDOWN"]);

const execute = promisify(execFile);

/** By name. Imported after container.ts, so the containers are gone when this cleanup runs. */
const existingNetworks = new Set<string>();

atProcessExit(() => {
    if (existingNetworks.size > 0)
        spawnSync(dockerCommand, ["network", "rm", "--force", ...existingNetworks]);
});

async function docker(...commandLine: string[]): Promise<string> {
    try {
        const {stdout} = await execute(dockerCommand, commandLine);
        return stdout.trim();
    } catch (error) {
        const reason = (error as {stderr?: string}).stderr?.trim() || (error as Error).message;
        throw new Error(`docker ${commandLine.slice(0, 2).join(" ")} failed: ${reason}`);
    }
}

/** Resolves whether a connection from the host to the address gets through or is turned away by the address. */
export function reachesFromHost(host: string, port: number): Promise<boolean> {
    return new Promise((resolve) => {
        const socket = net.connect({host, port});
        const finish = (reached: boolean): void => {
            socket.destroy();
            resolve(reached);
        };
        socket.setTimeout(reachAttemptMilliseconds, () => finish(false));
        socket.once("connect", () => finish(true));
        socket.once("error", (error: NodeJS.ErrnoException) => finish(!unreachableCodes.has(error.code ?? "")));
    });
}

export class IsolatedNetwork {
    /** The internal network of the servers. */
    readonly name: string;
    /** The network where a proxy publishes its port. */
    readonly outsideName: string;
    private removed = false;

    static async create(): Promise<IsolatedNetwork> {
        const network = new IsolatedNetwork(`${containerLabel}-${randomUUID()}`);
        const label = ["--label", containerLabel];
        existingNetworks.add(network.name);
        existingNetworks.add(network.outsideName);
        try {
            await docker("network", "create", ...label, "--internal", "--opt", "com.docker.network.bridge.inhibit_ipv4=true", network.name);
            await docker("network", "create", ...label, network.outsideName);
        } catch (error) {
            await network.remove();
            throw error;
        }
        return network;
    }

    private constructor(name: string) {
        this.name = name;
        this.outsideName = `${name}-outside`;
    }

    /**
     * Throws when the host reaches the address directly, so a test that passes through a proxy cannot pass without
     * it.
     */
    async refuseReachFromHost(what: string, address: {host: string; port: number}): Promise<void> {
        if (await reachesFromHost(address.host, address.port))
            throw new Error(`the host reaches ${what} at ${address.host}:${address.port}, past the proxies of the network`);
    }

    /** Removes both networks. Their containers have to be gone first. */
    async remove(): Promise<void> {
        if (this.removed)
            return;
        this.removed = true;
        await docker("network", "rm", "--force", this.name, this.outsideName);
        existingNetworks.delete(this.name);
        existingNetworks.delete(this.outsideName);
    }
}
