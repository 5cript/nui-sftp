// A docker container that runs for as long as one test needs it, with one of its ports published on the loopback
// interface or reached at the container's own address.
import {execFile, spawn, spawnSync} from "node:child_process";
import {randomUUID} from "node:crypto";
import {promisify} from "node:util";
import {atProcessExit} from "./process_exit.ts";
import {sleepSync} from "./utility.ts";

const dockerCommand = "docker";
/** Marks every container of the system tests, so leftovers can be found with docker ps --filter label=... */
export const containerLabel = "nui-sftp-system-test";
const loopbackAddress = "127.0.0.1";
const publishedPort = /:(\d+)\s*$/m;
const removalPollMilliseconds = 50;
/** How long docker may take to create a container after the command that asked for it was ended. */
const lateContainerMilliseconds = 2_000;

const execute = promisify(execFile);

export interface ContainerOptions {
    /** Tag of the image. */
    image: string;
    /** Directory with the Dockerfile the image is built from. */
    imageDirectory: string;
    /** The port the server listens on inside the container, published on a free port of the loopback interface. */
    port: number;
    /**
     * Reaches the port at the container's own address instead of publishing it, along with every other port of the
     * container: an FTP server's passive data connections go to ports it picks itself.
     */
    ownAddress?: boolean;
    /** Runs an init process as PID 1, for a server that does not reap the processes it starts. */
    init?: boolean;
    environment?: Record<string, string>;
    /**
     * Docker networks the container joins in place of the default one. ownAddress reaches the port at its address on
     * the first of them.
     */
    networks?: string[];
    /** The name other containers of its networks reach it by. */
    alias?: string;
    /** Replaces the command of the image. */
    command?: string[];
}

const builtImages = new Map<string, Promise<string>>();
/** By name, from before docker is asked to run them. */
const runningContainers = new Set<string>();
/** Those docker is still asked to run. Whether docker created them is open. */
const startingContainers = new Set<string>();
/** Ends the docker commands that are under way when the process ends. */
export const processEnd = new AbortController();

/** Removes the containers that exist and returns their names, without waiting for anything. */
function removeAtOnce(names: Iterable<string>): string[] {
    const {stdout} = spawnSync(dockerCommand, ["rm", "--force", "--volumes", ...names], {encoding: "utf8"});
    return (stdout ?? "").split("\n").filter((name) => name !== "");
}

atProcessExit(() => {
    processEnd.abort();
    if (runningContainers.size === 0)
        return;
    const removed = removeAtOnce(runningContainers);
    // docker may have created a container for a run that was ended just now. It shows by being removed.
    const awaited = new Set([...startingContainers].filter((name) => !removed.includes(name)));
    const deadline = Date.now() + lateContainerMilliseconds;
    while (awaited.size > 0 && Date.now() < deadline) {
        sleepSync(removalPollMilliseconds);
        for (const name of removeAtOnce(awaited))
            awaited.delete(name);
    }
});

/** Runs docker and resolves what it printed. */
async function docker(...commandLine: string[]): Promise<string> {
    try {
        const {stdout} = await execute(dockerCommand, commandLine, {signal: processEnd.signal});
        return stdout.trim();
    } catch (error) {
        const reason = (error as {stderr?: string}).stderr?.trim() || (error as Error).message;
        throw new Error(`docker ${commandLine[0]} failed: ${reason}`);
    }
}

/** Builds the image once per process. Docker's cache makes that quick when nothing changed. */
function buildImage(image: string, directory: string): Promise<string> {
    const built = builtImages.get(image) ?? docker("build", "--quiet", "--tag", image, directory);
    builtImages.set(image, built);
    return built;
}

function runArguments(options: ContainerOptions, name: string): string[] {
    const environment = Object.entries(options.environment ?? {}).flatMap(([name, value]) => ["--env", `${name}=${value}`]);
    const publish = options.ownAddress ? [] : ["--publish", `${loopbackAddress}::${options.port}`];
    const init = options.init ? ["--init"] : [];
    const networks = (options.networks ?? []).flatMap((network) => ["--network", network]);
    const alias = options.alias === undefined ? [] : ["--network-alias", options.alias];
    return [
        "run",
        "--detach",
        "--name",
        name,
        "--label",
        containerLabel,
        ...publish,
        ...init,
        ...environment,
        ...networks,
        ...alias,
        options.image,
        ...(options.command ?? []),
    ];
}

async function hostPortOf(name: string, port: number): Promise<number> {
    const mapping = await docker("port", name, `${port}/tcp`);
    const match = publishedPort.exec(mapping);
    if (match === null)
        throw new Error(`docker published no port for ${port}, it says "${mapping}"`);
    return Number(match[1]);
}

/** The address of the container on the network, or on the first one it is on without one. */
async function ownAddressOf(name: string, network: string | undefined): Promise<string> {
    const format =
        network === undefined
            ? "{{range .NetworkSettings.Networks}}{{.IPAddress}} {{end}}"
            : `{{(index .NetworkSettings.Networks ${JSON.stringify(network)}).IPAddress}}`;
    const address = await docker("inspect", "--format", format, name);
    const first = address.split(" ")[0];
    if (!first)
        throw new Error(`docker names no address of the container ${name}`);
    return first;
}

/** What the container wrote to stdout and stderr, or why docker could not tell. */
async function outputOf(name: string): Promise<string> {
    try {
        const {stdout, stderr} = await execute(dockerCommand, ["logs", name]);
        return `${stdout}${stderr}`;
    } catch (error) {
        return `docker logs failed: ${(error as Error).message}`;
    }
}

/** Where the port of the container is reached from the host. */
async function addressOf(name: string, options: ContainerOptions): Promise<{host: string; port: number}> {
    if (options.ownAddress)
        return {host: await ownAddressOf(name, options.networks?.[0]), port: options.port};
    return {host: loopbackAddress, port: await hostPortOf(name, options.port)};
}

export class Container {
    /** Names the container for docker, unique on the machine. */
    readonly name: string;
    /** The loopback interface, or the container's own address. */
    readonly host: string;
    /** The port on the host that leads to the container's port. */
    readonly port: number;
    /** Whether host is the container's own address, which the host reaches only where it reaches the docker bridge. */
    readonly ownAddress: boolean;

    /** Builds the image when needed and starts a new container from it. */
    static async start(options: ContainerOptions): Promise<Container> {
        await buildImage(options.image, options.imageDirectory);
        const name = `${containerLabel}-${randomUUID()}`;
        // Before the run: the process may end while docker still starts the container.
        runningContainers.add(name);
        startingContainers.add(name);
        let created = false;
        try {
            await docker(...runArguments(options, name));
            created = true;
            startingContainers.delete(name);
            const {host, port} = await addressOf(name, options);
            return new Container(name, host, port, options.ownAddress ?? false);
        } catch (error) {
            // A container that ended at once tells why in its output, which goes with it.
            const output = created ? await outputOf(name) : "";
            await Container.remove(name);
            if (!created)
                throw error;
            throw new Error(`${(error as Error).message}, the container's output:\n${output}`);
        }
    }

    /** Also when docker never got to create the container: it removes a missing one without complaint. */
    private static async remove(name: string): Promise<void> {
        await docker("rm", "--force", "--volumes", name);
        runningContainers.delete(name);
        startingContainers.delete(name);
    }

    private constructor(name: string, host: string, port: number, ownAddress: boolean) {
        this.name = name;
        this.host = host;
        this.port = port;
        this.ownAddress = ownAddress;
    }

    get running(): boolean {
        return runningContainers.has(this.name);
    }

    /**
     * Runs a command in the container and resolves the bytes it printed. Rejects when it fails, with what it wrote to
     * stderr.
     *
     * @param user The user the command runs as, root without one.
     * @param input What the command reads from stdin.
     */
    run(commandLine: string[], {user, input}: {user?: string; input?: string | Buffer} = {}): Promise<Buffer> {
        const userOption = user === undefined ? [] : ["--user", user];
        const child = spawn(dockerCommand, ["exec", "--interactive", ...userOption, this.name, ...commandLine], {
            signal: processEnd.signal,
        });
        const stdout: Buffer[] = [];
        const stderr: Buffer[] = [];
        child.stdout.on("data", (chunk: Buffer) => stdout.push(chunk));
        child.stderr.on("data", (chunk: Buffer) => stderr.push(chunk));
        child.stdin.end(input ?? "");
        return new Promise((resolve, reject) => {
            child.once("error", reject);
            child.once("close", (code) => {
                if (code === 0)
                    return resolve(Buffer.concat(stdout));
                const reason = Buffer.concat(stderr).toString("utf8").trim() || `exit code ${code}`;
                reject(new Error(`${commandLine.join(" ")} failed in the container: ${reason}`));
            });
        });
    }

    /** What the container wrote to stdout and stderr. */
    output(): Promise<string> {
        return outputOf(this.name);
    }

    /** Ends the container at once and removes it. */
    async stop(): Promise<void> {
        if (this.running)
            await Container.remove(this.name);
    }
}
