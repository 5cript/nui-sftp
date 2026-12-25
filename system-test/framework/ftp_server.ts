// An FTP server in a docker container, new for the test that starts it, reached at the container's own address so
// its passive data connections reach it too. Plain FTP only. The images are in containers/<kind>.
import path from "node:path";
import type {ContainerOptions} from "./container.ts";
import {ContainerServer} from "./container_server.ts";
import type {IsolatedNetwork} from "./network.ts";
import {containersRoot} from "./paths.ts";

/** As the images create them: the Dockerfiles of vsftpd and ProFTPD, server.py of pyftpdlib. */
const user = "test";
const password = "test";
const readyReply = "220";

/**
 * vsftpd lists SIZE but not MLST, ProFTPD both, pyftpdlib neither: saves to it replace the file without a check for
 * changes of others.
 */
export type FtpServerKind = "vsftpd" | "proftpd" | "pyftpdlib";

interface Image {
    port: number;
    /** vsftpd as PID 1 crashes when a session ends. */
    init: boolean;
}

const images: Record<FtpServerKind, Image> = {
    vsftpd: {port: 21, init: true},
    proftpd: {port: 21, init: false},
    pyftpdlib: {port: 2121, init: false},
};

export interface FtpServerOptions {
    kind: FtpServerKind;
    /** Tells the servers of a test apart, in messages and file names. */
    name?: string;
    startupTimeoutMilliseconds?: number;
    /** Puts the server on the network alone, where only its proxies reach it. */
    network?: IsolatedNetwork;
}

export const defaultFtpServerName = "ftp-server";

export class FtpServer extends ContainerServer {
    readonly kind: FtpServerKind;

    constructor(options: FtpServerOptions) {
        super({
            name: options.name ?? defaultFtpServerName,
            user,
            password,
            greeting: readyReply,
            startupTimeoutMilliseconds: options.startupTimeoutMilliseconds,
            network: options.network,
        });
        this.kind = options.kind;
    }

    protected override containerOptions(): ContainerOptions {
        const {port, init} = images[this.kind];
        return {
            image: `nui-sftp-system-test-${this.kind}`,
            imageDirectory: path.join(containersRoot, this.kind),
            port,
            ownAddress: true,
            init,
        };
    }
}
