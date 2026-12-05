// A named group of tests. Its setup runs once before the first test and its teardown once after the last. Tests
// share no home, no configuration and no application: each one runs on a fixture of its own, see fixture.ts.
import fs from "node:fs";
import path from "node:path";
import {after, before, describe, it} from "node:test";
import {Fixture} from "./fixture.ts";
import type {FixtureContext} from "./fixture.ts";
import {fileNameOf, testRoot, workRoot} from "./paths.ts";
import {runEveryStep, withTimeout} from "./utility.ts";

export const defaultTestTimeoutMilliseconds = 60_000;
/**
 * What the fixture teardown gets on top of the test's timeout before the runner gives the test up. The applications
 * of a test stop at the same time, so it covers the grace period of a stop whatever their number.
 */
const teardownAllowanceMilliseconds = 20_000;
const suiteHookTimeoutMilliseconds = 120_000;
const testFileSuffix = /\.test\.ts$/;

export interface TestOptions {
    /** For the fixture setup and the test body together. */
    timeoutMilliseconds?: number;
    /** Skips the test, with the reason when it is a text. */
    skip?: boolean | string;
}

/** A fixture class that accepts the suite it is used in. */
export type FixtureClass<SuiteType extends Suite, FixtureType extends Fixture<any>> = new (
    context: FixtureContext<SuiteType>,
) => FixtureType;

export type TestBody<FixtureType> = (fixture: FixtureType) => Promise<void> | void;

interface RegisteredTest {
    name: string;
    fixtureClass: FixtureClass<any, Fixture<any>>;
    body: TestBody<any>;
    options: TestOptions;
}

function isFixtureClass(candidate: unknown): boolean {
    return candidate === Fixture || (typeof candidate === "function" && candidate.prototype instanceof Fixture);
}

function suiteDirectory(testFile: string | undefined, suiteName: string): string {
    const file = testFile === undefined ? "unknown-file" : path.relative(testRoot, testFile).replace(testFileSuffix, "");
    return path.join(workRoot, fileNameOf(file), fileNameOf(suiteName));
}

export class Suite {
    readonly name: string;
    private readonly tests: RegisteredTest[] = [];
    private defined = false;
    private directory = "";

    constructor(name: string) {
        this.name = name;
    }

    /** Override to prepare what all tests of the suite need. */
    async setup(): Promise<void> {}

    /** Override to undo the setup. Runs also when the setup or a test failed, so it must cope with a partial setup. */
    async teardown(): Promise<void> {}

    /** Hands the suite to the callback, which adds the tests, and registers the suite with the test runner. */
    define(addTests: (suite: this) => void): void {
        if (this.defined)
            throw new Error(`suite "${this.name}" is defined already`);
        addTests(this);
        this.defined = true;
        if (this.tests.length === 0)
            throw new Error(`suite "${this.name}" has no tests`);

        describe(this.name, () => {
            before((context) => this.begin(context.filePath), {timeout: suiteHookTimeoutMilliseconds});
            after(() => this.teardown(), {timeout: suiteHookTimeoutMilliseconds});
            for (const test of this.tests) {
                const timeout = this.timeoutOf(test) + teardownAllowanceMilliseconds;
                it(test.name, {timeout, skip: test.options.skip}, () => this.runTest(test));
            }
        });
    }

    /** Adds a test. The fixture class is not optional: a test that needs nothing names Fixture itself. */
    test<FixtureType extends Fixture<any>>(
        fixtureClass: FixtureClass<this, FixtureType>,
        name: string,
        body: TestBody<FixtureType>,
        options: TestOptions = {},
    ): void {
        if (this.defined)
            throw new Error(`test "${name}" comes too late, suite "${this.name}" takes tests only inside define()`);
        if (!isFixtureClass(fixtureClass))
            throw new TypeError(`test "${name}" of suite "${this.name}" needs a fixture class, Fixture itself when it needs nothing`);
        if (this.tests.some((test) => fileNameOf(test.name) === fileNameOf(name)))
            throw new Error(`suite "${this.name}" has a test named "${name}" already`);
        this.tests.push({name, fixtureClass, body, options});
    }

    private timeoutOf(test: RegisteredTest): number {
        return test.options.timeoutMilliseconds ?? defaultTestTimeoutMilliseconds;
    }

    private async begin(testFile: string | undefined): Promise<void> {
        this.directory = suiteDirectory(testFile, this.name);
        fs.rmSync(this.directory, {recursive: true, force: true});
        await this.setup();
    }

    private createFixture(test: RegisteredTest): Fixture<any> {
        const directory = path.join(this.directory, fileNameOf(test.name));
        fs.rmSync(directory, {recursive: true, force: true});
        fs.mkdirSync(directory, {recursive: true});
        return new test.fixtureClass({suite: this, testName: test.name, directory});
    }

    private async runTest(test: RegisteredTest): Promise<void> {
        const fixture = this.createFixture(test);
        await runEveryStep([
            () => withTimeout(this.setupAndRun(fixture, test), this.timeoutOf(test), `test "${test.name}"`),
            () => fixture.refuseBrokenApplications(),
            () => fixture.teardown(),
            () => fixture.finish(),
        ]);
    }

    private async setupAndRun(fixture: Fixture<any>, test: RegisteredTest): Promise<void> {
        await fixture.setup();
        await test.body(fixture);
    }
}
