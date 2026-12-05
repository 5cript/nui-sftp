// Nothing a test started may outlive the test process, whatever ends it.
const interruptedExitCode = 130;

const cleanups: Array<() => void> = [];

process.on("exit", () => {
    for (const cleanup of cleanups)
        cleanup();
});
// SIGHUP too: the applications run in sessions of their own, a closed terminal does not reach them.
for (const signal of ["SIGHUP", "SIGINT", "SIGTERM"] as const)
    process.on(signal, () => process.exit(interruptedExitCode));

/** Runs the cleanup when the process ends. It cannot wait for anything, so it has to work synchronously. */
export function atProcessExit(cleanup: () => void): void {
    cleanups.push(cleanup);
}
