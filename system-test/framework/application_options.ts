// What an application start can be told, and what it does when it is told nothing.
import path from "node:path";
import type {Home} from "./home.ts";
import {applicationExecutable, fileNameOf, windowedVariable} from "./paths.ts";

export interface Viewport {
    width: number;
    height: number;
}

export interface ApplicationOptions {
    /** The home directory the application runs on. Several applications may run on the same one. */
    home: Home;
    /** Tells the applications of a test apart, in messages and file names. */
    name?: string;
    /** Receives stdout and stderr of the process, which carry the application's log. */
    outputFile?: string;
    /** The executable to start instead of the one the test run was given. */
    executable?: string;
    /** Size of the page of a headless application. */
    viewport?: Viewport;
    /** A real window on the desktop instead of a headless application. */
    windowed?: boolean;
    /** Further command line arguments. */
    arguments?: string[];
    /** Added to the environment of the process, wins over everything else. */
    environment?: Record<string, string>;
    startupTimeoutMilliseconds?: number;
}

export type ResolvedApplicationOptions = Required<ApplicationOptions>;

export interface StopOptions {
    /** How long the application gets to exit on its own before its process group is killed. */
    gracePeriodMilliseconds?: number;
}

export const defaultApplicationName = "application";
export const defaultViewport: Viewport = {width: 1600, height: 1000};
export const defaultStartupTimeoutMilliseconds = 30_000;
export const defaultStopGracePeriodMilliseconds = 10_000;

/** Fills in every option that was left out. */
export function resolveApplicationOptions(options: ApplicationOptions): ResolvedApplicationOptions {
    const name = options.name ?? defaultApplicationName;
    return {
        home: options.home,
        name,
        outputFile: options.outputFile ?? path.join(path.dirname(options.home.directory), `${fileNameOf(name)}.log`),
        executable: options.executable ?? applicationExecutable(),
        viewport: options.viewport ?? defaultViewport,
        windowed: options.windowed ?? process.env[windowedVariable] === "1",
        arguments: options.arguments ?? [],
        environment: options.environment ?? {},
        startupTimeoutMilliseconds: options.startupTimeoutMilliseconds ?? defaultStartupTimeoutMilliseconds,
    };
}
