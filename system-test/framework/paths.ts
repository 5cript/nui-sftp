// Where the system tests find the application and where they write. Everything they create lives below
// build/system-test.
import path from "node:path";

export const repositoryRoot = path.resolve(import.meta.dirname, "..", "..");
export const testRoot = path.join(repositoryRoot, "system-test", "tests");
/** One directory with a Dockerfile per kind of server the tests start. */
export const containersRoot = path.join(repositoryRoot, "system-test", "containers");
/** Has to pass before any test of testRoot is started. */
export const preTestFile = path.join(repositoryRoot, "system-test", "pre_test.test.ts");
export const workRoot = path.join(repositoryRoot, "build", "system-test");

export const applicationVariable = "SYSTEM_TEST_APPLICATION";
export const windowedVariable = "SYSTEM_TEST_WINDOWED";

const longestFileName = 80;
/** The most a DNS label may hold. */
const longestHostName = 63;

/** The executable of the application under test. It is given from the outside, run.ts passes it on. */
export function applicationExecutable(): string {
    const executable = process.env[applicationVariable];
    if (executable === undefined || executable === "")
        throw new Error(`no application to test, ${applicationVariable} is not set`);
    return path.resolve(executable);
}

/** A form of a suite, test or application name that is safe as a file name. */
export function fileNameOf(text: string): string {
    const cleaned = text
        .toLowerCase()
        .replace(/[^a-z0-9]+/g, "-")
        .replace(/^-+|-+$/g, "");
    return cleaned.slice(0, longestFileName) || "unnamed";
}

/** A form of a name that is a DNS label: the file name form, cut to what a label holds. */
export function hostNameOf(text: string): string {
    return fileNameOf(text).slice(0, longestHostName).replace(/-+$/, "") || "unnamed";
}
