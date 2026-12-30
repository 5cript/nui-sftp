import fs from "node:fs";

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

const listenState = "0A";
const socketTable = "/proc/net/tcp";

function hexadecimal(value: number, digits: number): string {
    return value.toString(16).toUpperCase().padStart(digits, "0");
}

/** An IPv4 address and port as /proc/net/tcp writes them on a little endian machine: 127.0.0.1:80 is 0100007F:0050. */
function socketTableAddress(address: string, port: number): string {
    const bytes = address.split(".").map((byte) => hexadecimal(Number(byte), 2));
    return `${bytes.reverse().join("")}:${hexadecimal(port, 4)}`;
}

/** The inodes of the sockets that listen on exactly this IPv4 address and TCP port. */
function listenerInodes(address: string, port: number): string[] {
    const localAddress = socketTableAddress(address, port);
    return fs
        .readFileSync(socketTable, "utf8")
        .split("\n")
        .map((line) => line.trim().split(/\s+/))
        .filter((fields) => fields[1] === localAddress && fields[3] === listenState)
        .map((fields) => fields[9] ?? "");
}

/**
 * Whether a socket of the process listens on the TCP port of the IPv4 address. The same port of another address may
 * belong to another process. It reads /proc, so it is for Linux.
 */
export function listensOn(processId: number, address: string, port: number): boolean {
    const sockets = new Set(listenerInodes(address, port).map((inode) => `socket:[${inode}]`));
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
