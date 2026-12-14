// Entries for the configuration of a home, in the complete form the application writes them itself. An entry that
// lacks a field makes the application add the default and tell the user about it in a dialog.
//
//   home.editConfiguration((configuration) => {
//       skipOnboarding(configuration);
//       configuration.sessions["workstation"] = shellSession();
//   });
import fs from "node:fs";
import type {FtpServer} from "./ftp_server.ts";
import type {Configuration, Home} from "./home.ts";
import type {SshServer} from "./ssh_server.ts";

const defaultShell = "/bin/bash";
/** No profile and no rc file: the shell of a test does not depend on the machine it runs on. */
const defaultShellArguments = ["--noprofile", "--norc", "-i"];
const privateDirectoryMode = 0o700;
/** Takes everything from the options of that name in the configuration. */
const defaultOptionsReference = {$ref: "default"};

/** Where a session connects to. An SshServer is one, a relay in front of it another. */
export interface ServerAddress {
    readonly host: string;
    readonly port: number;
}

/** One entry of configuration.sessions: a server or a local shell the toolbar offers. */
export type SessionConfiguration = Record<string, any>;

/** One entry of configuration.sessionLayouts.ssh, .shell or .ftp: a saved layout for the sessions of that type. */
export type SessionLayout = Record<string, any>;

export interface ShellSessionOptions {
    command?: string;
    arguments?: string[];
}

/** The engine options that sessions on a server share, connecting to the address without reconnects. */
function commonServerEngineOptions(address: ServerAddress): Record<string, any> {
    return {
        host: address.host,
        port: address.port,
        remoteFavorites: [],
        maxReconnectAttempts: 0,
        maxReconnectBackoffMs: 16000,
        sftpOptions: {},
    };
}

function commonSessionOptions(): SessionConfiguration {
    return {
        historyOptions: {...defaultOptionsReference},
        icon: "",
        queueOptions: {},
        startupSession: false,
        terminalOptions: {},
        termios: {controlFlags: {}, inputFlags: {}, localFlags: {}, outputFlags: {}},
    };
}

/** The application does not show its tour of a first start, which covers the page. */
export function skipOnboarding(configuration: Configuration): void {
    configuration.uiOptions.onboardingCompleted = true;
}

/** A local shell. It needs no server: a terminal, the local files, the command history and the snippets. */
export function shellSession(options: ShellSessionOptions = {}): SessionConfiguration {
    return {
        ...commonSessionOptions(),
        type: "shell",
        engine: {
            command: options.command ?? defaultShell,
            arguments: options.arguments ?? defaultShellArguments,
            cleanEnvironment: false,
            exitTimeoutSeconds: 5,
            isPty: true,
        },
    };
}

/** A saved layout that every type of session can show: the terminal alone. */
export function terminalLayout(): SessionLayout {
    return {main: {type: "tab-area", widgets: ["terminal"], currentIndex: 0}};
}

/**
 * A session on an SSH server of the test, logging in with the key pair of the server object. Everything SSH reads
 * comes from the .ssh directory of the home: no agent, no SSH configuration file and no keys of the real user.
 * The application asks about the host key unless trustHostKeys() ran for the home.
 *
 * @param address Where the session connects to instead of the server itself, such as a relay in front of it.
 */
export function sshSession(home: Home, server: SshServer, address: ServerAddress = server): SessionConfiguration {
    return {
        ...commonSessionOptions(),
        type: "ssh",
        engine: {
            ...commonServerEngineOptions(address),
            user: server.user,
            users: [{name: server.user, sshKeyPrivate: server.privateKeyFile, sshKeyPublic: server.publicKeyFile}],
            sshKeyPrivate: server.privateKeyFile,
            sshKeyPublic: server.publicKeyFile,
            openSftpByDefault: true,
            sshOptions: {
                ...defaultOptionsReference,
                bypassConfig: true,
                sshDirectory: home.sshDirectory,
                tryAgentForAuthentication: false,
                usePasswordAuth: false,
                usePublicKeyAutoAuth: false,
            },
        },
    };
}

/**
 * A session on an FTP server of the test over plain FTP, logging in as its user. The application asks for the
 * password at each connect, answerPasswordPrompt() gives it.
 */
export function ftpSession(server: FtpServer): SessionConfiguration {
    return {
        ...commonSessionOptions(),
        type: "ftp",
        engine: {
            ...commonServerEngineOptions(server),
            users: [{name: server.user}],
            tlsMode: "Plain",
            ftpOptions: {...defaultOptionsReference},
        },
    };
}

/**
 * Adds the host keys of the server to the known hosts of the home, so a session to it is not asked about them.
 *
 * @param address Where the sessions connect to instead of the server itself: known hosts go by the address.
 */
export async function trustHostKeys(home: Home, server: SshServer, address: ServerAddress = server): Promise<void> {
    fs.mkdirSync(home.sshDirectory, {recursive: true, mode: privateDirectoryMode});
    fs.appendFileSync(home.knownHostsFile, await server.knownHostsLines(address));
}
