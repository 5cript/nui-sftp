import fs from "node:fs";
import net from "node:net";

export class TimeoutError extends Error {
    constructor(message: string) {
        super(message);
        this.name = "TimeoutError";
    }
}

export function sleep(milliseconds: number): Promise<void> {
    return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

/** Blocks the thread. Only for where nothing can be awaited, such as the end of the process. */
export function sleepSync(milliseconds: number): void {
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, milliseconds);
}

/** A TCP port on the loopback interface that was free a moment ago. */
export function findFreePort(): Promise<number> {
    return new Promise((resolve, reject) => {
        const server = net.createServer();
        server.once("error", reject);
        server.listen(0, "127.0.0.1", () => {
            const {port} = server.address() as net.AddressInfo;
            server.close(() => resolve(port));
        });
    });
}

const listenState = "0A";
const socketTables = ["/proc/net/tcp", "/proc/net/tcp6"];

/** The inodes of the sockets that listen on a TCP port, as /proc/net/tcp lists them. */
function listenerInodes(port: number): string[] {
    const portSuffix = `:${port.toString(16).toUpperCase().padStart(4, "0")}`;
    return socketTables
        .filter((table) => fs.existsSync(table))
        .flatMap((table) => fs.readFileSync(table, "utf8").split("\n"))
        .map((line) => line.trim().split(/\s+/))
        .filter((fields) => fields[1]?.endsWith(portSuffix) && fields[3] === listenState)
        .map((fields) => fields[9] ?? "");
}

/** Whether a socket of the process listens on the TCP port. It reads /proc, so it is for Linux. */
export function listensOnPort(processId: number, port: number): boolean {
    const sockets = new Set(listenerInodes(port).map((inode) => `socket:[${inode}]`));
    const descriptors = `/proc/${processId}/fd`;
    return fs.readdirSync(descriptors).some((descriptor) => {
        try {
            return sockets.has(fs.readlinkSync(`${descriptors}/${descriptor}`));
        } catch {
            // Closed since the directory was read.
            return false;
        }
    });
}

/** Rejects with a TimeoutError when the work takes longer. The work itself is not interrupted. */
export async function withTimeout<Result>(work: Promise<Result>, milliseconds: number, what: string): Promise<Result> {
    let timer: NodeJS.Timeout | undefined;
    const expired = new Promise<never>((_resolve, reject) => {
        timer = setTimeout(() => reject(new TimeoutError(`${what} did not finish within ${milliseconds} ms`)), milliseconds);
    });
    try {
        return await Promise.race([work, expired]);
    } finally {
        clearTimeout(timer);
    }
}

/** Throws what failed: the error itself when it was one, all of them together otherwise. */
function throwFailures(errors: unknown[]): void {
    if (errors.length === 1)
        throw errors[0];
    if (errors.length > 1)
        throw new AggregateError(errors, errors.map((error) => (error instanceof Error ? error.message : String(error))).join("\n"));
}

/** Runs every step in order, also after one of them failed, then throws what failed. */
export async function runEveryStep(steps: Array<() => Promise<void> | void>): Promise<void> {
    const errors: unknown[] = [];
    for (const step of steps) {
        try {
            await step();
        } catch (error) {
            errors.push(error);
        }
    }
    throwFailures(errors);
}

/** Runs every step at the same time and waits for all of them, also after one failed, then throws what failed. */
export async function runEveryStepAtOnce(steps: Array<() => Promise<void> | void>): Promise<void> {
    const outcomes = await Promise.allSettled(steps.map(async (step) => step()));
    throwFailures(outcomes.filter((outcome) => outcome.status === "rejected").map((outcome) => outcome.reason));
}
