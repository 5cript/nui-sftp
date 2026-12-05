import assert from "node:assert/strict";
import net from "node:net";
import {Fixture, Suite} from "../framework/index.ts";
import type {Relay} from "../framework/index.ts";

const loopbackAddress = "127.0.0.1";

/** A server that answers everything it gets in upper case, with a relay in front of it. */
class RelayedServer extends Fixture {
    relay!: Relay;
    private server: net.Server | null = null;
    private readonly clients: net.Socket[] = [];

    override async setup(): Promise<void> {
        const server = net.createServer((socket) => {
            socket.on("data", (data) => socket.write(data.toString().toUpperCase()));
            socket.on("error", () => socket.destroy());
        });
        await new Promise<void>((resolve) => server.listen(0, loopbackAddress, resolve));
        this.server = server;
        this.relay = await this.startRelay({host: loopbackAddress, port: (server.address() as net.AddressInfo).port});
    }

    override async teardown(): Promise<void> {
        for (const client of this.clients)
            client.destroy();
        await this.relay?.stop();
        await new Promise<void>((resolve) => (this.server === null ? resolve() : this.server.close(() => resolve())));
    }

    /** A connection to the relay that collects what it receives. */
    async connect(): Promise<{socket: net.Socket; received: () => string; ended: Promise<void>}> {
        const socket = net.connect({host: this.relay.host, port: this.relay.port});
        this.clients.push(socket);
        let received = "";
        socket.on("data", (data) => (received += data.toString()));
        const ended = new Promise<void>((resolve) => socket.once("close", () => resolve()));
        await new Promise<void>((resolve, reject) => socket.once("connect", resolve).once("error", reject));
        return {socket, received: () => received, ended};
    }
}

function nextData(socket: net.Socket): Promise<void> {
    return new Promise((resolve) => socket.once("data", () => resolve()));
}

new Suite("Relay").define((suite) => {
    suite.test(RelayedServer, "a relay passes on in both directions", async (fixture) => {
        const client = await fixture.connect();
        client.socket.write("hello");
        await nextData(client.socket);
        assert.equal(client.received(), "HELLO");
        assert.equal(fixture.relay.connectionCount, 1);
    });

    suite.test(RelayedServer, "a held relay takes connections and keeps back what arrives until its release", async (fixture) => {
        fixture.relay.hold();
        const client = await fixture.connect();
        await fixture.relay.waitForConnections(1);
        client.socket.write("one ");
        client.socket.write("two");

        fixture.relay.release();
        while (client.received().length < "ONE TWO".length)
            await nextData(client.socket);
        assert.equal(client.received(), "ONE TWO");
    });

    suite.test(RelayedServer, "a dropped relay ends its connections and takes new ones", async (fixture) => {
        const first = await fixture.connect();
        await fixture.relay.waitForConnections(1);

        fixture.relay.drop();
        await first.ended;
        await fixture.relay.waitForNoOpenConnection();

        const second = await fixture.connect();
        second.socket.write("again");
        await nextData(second.socket);
        assert.equal(second.received(), "AGAIN");
        assert.deepEqual([fixture.relay.connectionCount, fixture.relay.openConnectionCount], [2, 1]);
    });
});
