// A throwaway home directory: HOME and every XDG directory point into it, so an application started on it never
// sees the real configuration, command history or ~/.ssh. Several applications may share one home.
import fs from "node:fs";
import path from "node:path";

const applicationDirectoryName = "nui-sftp";
/** A release build keeps its configuration in this file. */
const configurationFileName = "persistence.json";
const sshDirectoryName = ".ssh";
const knownHostsFileName = "known_hosts";
const jsonIndentation = 4;

/** The content of the configuration file. Its form is the application's, the tests do not model it. */
export type Configuration = Record<string, any>;

export class Home {
    readonly directory: string;
    readonly configDirectory: string;
    readonly stateDirectory: string;
    readonly dataDirectory: string;
    readonly cacheDirectory: string;

    /** Creates the directory, empty. An application that starts on it behaves like on its first start. */
    static create(directory: string): Home {
        fs.rmSync(directory, {recursive: true, force: true});
        fs.mkdirSync(directory, {recursive: true});
        return new Home(directory);
    }

    constructor(directory: string) {
        this.directory = directory;
        this.configDirectory = path.join(directory, ".config");
        this.stateDirectory = path.join(directory, ".local", "state");
        this.dataDirectory = path.join(directory, ".local", "share");
        this.cacheDirectory = path.join(directory, ".cache");
    }

    /** The environment that makes an application use this home. */
    environment(): Record<string, string> {
        return {
            HOME: this.directory,
            XDG_CONFIG_HOME: this.configDirectory,
            XDG_STATE_HOME: this.stateDirectory,
            XDG_DATA_HOME: this.dataDirectory,
            XDG_CACHE_HOME: this.cacheDirectory,
        };
    }

    /** Where the application keeps its configuration, such as persistence.json. */
    get applicationConfigDirectory(): string {
        return path.join(this.configDirectory, applicationDirectoryName);
    }

    /** Where the application keeps its log files. */
    get applicationStateDirectory(): string {
        return path.join(this.stateDirectory, applicationDirectoryName);
    }

    /** The configuration file. It does not exist before an application ran on the home. */
    get configurationFile(): string {
        return path.join(this.applicationConfigDirectory, configurationFileName);
    }

    get hasConfiguration(): boolean {
        return fs.existsSync(this.configurationFile);
    }

    /** The configuration as the application last saved it. */
    readConfiguration(): Configuration {
        if (!this.hasConfiguration)
            throw new Error(`${this.configurationFile} does not exist, an application writes it with its defaults when it starts on the home`);
        return JSON.parse(fs.readFileSync(this.configurationFile, "utf8")) as Configuration;
    }

    /**
     * Changes the configuration in place while no application runs on the home:
     *   home.editConfiguration((configuration) => { configuration.uiOptions.theme = "Nebula"; });
     */
    editConfiguration(change: (configuration: Configuration) => void): void {
        const configuration = this.readConfiguration();
        change(configuration);
        this.writeConfiguration(configuration);
    }

    /** Writes the configuration file while no application runs on the home, also on a home that has none yet. */
    writeConfiguration(configuration: Configuration): void {
        fs.mkdirSync(this.applicationConfigDirectory, {recursive: true});
        fs.writeFileSync(this.configurationFile, `${JSON.stringify(configuration, null, jsonIndentation)}\n`);
    }

    /** The SSH directory of sessions made by sshSession(). */
    get sshDirectory(): string {
        return path.join(this.directory, sshDirectoryName);
    }

    /** The known hosts file of sessions made by sshSession(): the one of their SSH directory. */
    get knownHostsFile(): string {
        return path.join(this.sshDirectory, knownHostsFileName);
    }
}
