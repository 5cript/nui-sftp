// Runs the system tests: npm run test:system -- [options] [part of a test file name ...]
import fs from "node:fs";
import path from "node:path";
import {run} from "node:test";
import {spec} from "node:test/reporters";
import {parseArgs} from "node:util";
import {applicationVariable, preTestFile, testRoot, windowedVariable} from "./framework/paths.ts";

const testFilePattern = "**/*.test.ts";
const defaultJobs = "2";
const failureExitCode = 1;

const usage = `npm run test:system -- [options] [part of a test file name ...]

  --application <file>  executable of the application to test, required
  --filter <pattern>    only tests whose name matches the regular expression
  --jobs <count>        test files that run at the same time, default ${defaultJobs}
  --windowed            real windows instead of headless applications
  --help                this text
`;

const {values: options, positionals: fileFilters} = parseArgs({
    allowPositionals: true,
    options: {
        application: {type: "string"},
        filter: {type: "string"},
        jobs: {type: "string", default: defaultJobs},
        windowed: {type: "boolean", default: false},
        help: {type: "boolean", default: false},
    },
});

/** The test files run in processes of their own and read their settings from the environment. */
function passSettingsOn(): string {
    if (options.application === undefined)
        throw new Error(`--application is missing\n\n${usage}`);
    const application = path.resolve(options.application);
    process.env[applicationVariable] = application;
    if (options.windowed)
        process.env[windowedVariable] = "1";
    return application;
}

function selectTestFiles(): string[] {
    const files = fs.globSync(testFilePattern, {cwd: testRoot}).sort();
    const selected = files.filter((file) => fileFilters.length === 0 || fileFilters.some((filter) => file.includes(filter)));
    if (selected.length === 0)
        throw new Error(`no test file below ${testRoot} matches ${fileFilters.join(", ")}`);
    return selected.map((file) => path.join(testRoot, file));
}

/** Resolves whether every test passed. */
function runTestFiles(files: string[], testNamePattern?: string): Promise<boolean> {
    return new Promise((resolve) => {
        let passed = true;
        const events = run({
            files,
            concurrency: Number(options.jobs),
            testNamePatterns: testNamePattern === undefined ? undefined : [new RegExp(testNamePattern)],
        });
        events.on("test:fail", () => {
            passed = false;
        });
        const report = events.compose(spec);
        report.once("end", () => resolve(passed));
        report.pipe(process.stdout, {end: false});
    });
}

async function main(): Promise<void> {
    if (options.help) {
        process.stdout.write(usage);
        return;
    }
    const application = passSettingsOn();
    const files = selectTestFiles();
    if (!(await runTestFiles([preTestFile])))
        throw new Error(`\nThe pre test failed: ${application} cannot be started and tested. No test was run.`);
    if (!(await runTestFiles(files, options.filter)))
        process.exitCode = failureExitCode;
}

try {
    await main();
} catch (error) {
    process.stderr.write(`${error instanceof Error ? error.message : String(error)}\n`);
    process.exitCode = failureExitCode;
}
