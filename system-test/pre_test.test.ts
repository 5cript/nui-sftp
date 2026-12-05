// What every run does first: can the application under test be started, controlled and stopped at all? When this
// fails, run.ts starts no test.
import assert from "node:assert/strict";
import {Fixture, Suite} from "./framework/index.ts";

new Suite("Pre test").define((suite) => {
    suite.test(Fixture, "the application starts and stops", async (fixture) => {
        const application = await fixture.startApplication({home: fixture.createHome()});
        assert.ok(application.running);
        await application.stop();
        assert.ok(!application.running);
    });

    suite.test(Fixture, "the application is a build with test injections", async (fixture) => {
        const application = await fixture.startApplication({home: fixture.createHome()});
        assert.ok(
            await application.hasTestInjections(),
            "the frontend has no data-test attributes, build the application with the CMake preset release-test (NUI_SFTP_TEST_INJECTIONS)",
        );
    });
});
