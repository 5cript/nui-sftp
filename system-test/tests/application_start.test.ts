import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import {Fixture, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";
import {listensOnPort} from "../framework/utility.ts";

const configFileName = "persistence.json";

/** One application on an empty home, both of the test alone. */
class StartedApplication extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        this.application = await this.startApplication({home: this.createHome()});
    }
}

new Suite("Application start").define((suite) => {
    suite.test(StartedApplication, "the first start writes the configuration into the home", async (fixture) => {
        const {application} = fixture;
        assert.ok(application.running);
        assert.ok(fs.existsSync(path.join(application.home.applicationConfigDirectory, configFileName)));
    });

    suite.test(StartedApplication, "the DevTools port answers", async (fixture) => {
        const response = await fetch(`http://127.0.0.1:${fixture.application.devToolsPort}/json/version`);
        assert.equal(response.status, 200);
    });

    suite.test(StartedApplication, "a stopped application starts again on its home", async (fixture) => {
        const {application} = fixture;
        const firstProcess = application.processId;
        await application.restart();
        assert.ok(application.running);
        assert.notEqual(application.processId, firstProcess);
    });

    suite.test(StartedApplication, "an application that ended on its own starts again", async (fixture) => {
        const {application} = fixture;
        const firstProcess = application.processId;
        process.kill(firstProcess, "SIGKILL");
        assert.equal(await application.waitForExit(), "SIGKILL");
        assert.ok(!application.running);

        await application.start();
        assert.ok(application.running);
        assert.notEqual(application.processId, firstProcess);
        assert.equal(await application.hasTestInjections(), true);
    });

    suite.test(Fixture, "the DevTools port of an application is a port of its own process", async (fixture) => {
        const home = fixture.createHome();
        const first = await fixture.startApplication({home, name: "first"});
        const second = await fixture.startApplication({home, name: "second"});
        assert.ok(listensOnPort(first.processId, first.devToolsPort));
        assert.ok(listensOnPort(second.processId, second.devToolsPort));
        assert.ok(!listensOnPort(first.processId, second.devToolsPort));
        assert.ok(!listensOnPort(second.processId, first.devToolsPort));
    });

    suite.test(Fixture, "the environment of a start wins over what the tests keep away", async (fixture) => {
        const agentSocket = path.join(fixture.directory, "agent.socket");
        const application = await fixture.startApplication({
            home: fixture.createHome(),
            environment: {SSH_AUTH_SOCK: agentSocket},
        });
        const environment = fs.readFileSync(`/proc/${application.processId}/environ`, "utf8").split("\0");
        assert.ok(environment.includes(`SSH_AUTH_SOCK=${agentSocket}`));
    });

    suite.test(Fixture, "a finished test cannot start anything", async (fixture) => {
        const home = fixture.createHome();
        const application = await fixture.startApplication({home});
        await fixture.finish();
        await assert.rejects(fixture.startApplication({home}), /is over/);
        await assert.rejects(fixture.startSshServer(), /is over/);
        await assert.rejects(application.start(), /stopped for good/);
        await assert.rejects(application.restart(), /stopped for good/);
    });

    suite.test(Fixture, "two applications run at the same time on one home", async (fixture) => {
        const home = fixture.createHome();
        const first = await fixture.startApplication({home, name: "first"});
        const second = await fixture.startApplication({home, name: "second"});
        assert.ok(first.running);
        assert.ok(second.running);
        assert.notEqual(first.processId, second.processId);
    });
});
