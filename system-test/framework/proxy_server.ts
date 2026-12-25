// A proxy in a docker container, new for the test that starts it: Dante for SOCKS5, Squid for HTTP CONNECT. It is on
// an isolated network and on that network's outside one, where its port is published on the loopback interface, so it
// is the host's way to the servers of the isolated network. The images are in containers/dante and containers/squid.
import path from "node:path";
import type {ContainerOptions} from "./container.ts";
import {ContainerServer} from "./container_server.ts";
import type {IsolatedNetwork} from "./network.ts";
import {containersRoot} from "./paths.ts";

/** As the images create them, for the configurations that ask for a login. */
const user = "proxyuser";
const password = "proxypass";

export type ProxyKind = "socks5" | "http";

interface Image {
    directory: string;
    port: number;
    /** A request any configuration answers, and how the answer begins. */
    request: string | Buffer;
    reply: string;
    command: (login: boolean) => string[];
}

const images: Record<ProxyKind, Image> = {
    socks5: {
        directory: "dante",
        port: 1080,
        // Offers no login: the version comes back also from a configuration that wants one.
        request: Buffer.from([5, 1, 0]),
        reply: "\x05",
        command: (login) => ["/usr/sbin/sockd", "-f", login ? "/etc/sockd-login.conf" : "/etc/sockd-open.conf"],
    },
    http: {
        directory: "squid",
        port: 3128,
        // Squid only opens tunnels, everything else gets an error page.
        request: "GET / HTTP/1.0\r\n\r\n",
        reply: "HTTP/",
        command: (login) => [
            "/usr/sbin/squid",
            "-N",
            "-d",
            "1",
            "-f",
            login ? "/etc/squid/squid-login.conf" : "/etc/squid/squid-open.conf",
        ],
    },
};

/** Both proxies refuse a tunnel to it, Squid also to any port that no SSH or FTP server of the images listens on. */
export const refusedPort = 9;

export interface ProxyServerOptions {
    kind: ProxyKind;
    /** The servers the proxy leads to. */
    network: IsolatedNetwork;
    /** Lets only a client through that logs in with user and password. */
    login?: boolean;
    /** Tells the proxies of a test apart, in messages. */
    name?: string;
    startupTimeoutMilliseconds?: number;
}

export const defaultProxyServerName = "proxy";

export class ProxyServer extends ContainerServer {
    readonly kind: ProxyKind;
    readonly login: boolean;
    /** The network of the servers it leads to. */
    readonly servedNetwork: IsolatedNetwork;

    constructor(options: ProxyServerOptions) {
        const {request, reply} = images[options.kind];
        super({
            name: options.name ?? defaultProxyServerName,
            user,
            password,
            greeting: reply,
            request,
            startupTimeoutMilliseconds: options.startupTimeoutMilliseconds,
        });
        this.kind = options.kind;
        this.login = options.login ?? false;
        this.servedNetwork = options.network;
    }

    protected override containerOptions(): ContainerOptions {
        const {directory, port, command} = images[this.kind];
        return {
            image: `nui-sftp-system-test-${directory}`,
            imageDirectory: path.join(containersRoot, directory),
            port,
            // The port is published on the outside network, the only one with a gateway.
            networks: [this.servedNetwork.outsideName, this.servedNetwork.name],
            command: command(this.login),
        };
    }
}
