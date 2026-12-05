// A throwaway home directory: HOME and every XDG directory point into it, so an application started on it never
// sees the real configuration, command history or ~/.ssh. Several applications may share one home.
import fs from "node:fs";
import path from "node:path";

const applicationDirectoryName = "nui-sftp";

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
}
