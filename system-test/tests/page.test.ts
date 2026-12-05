import assert from "node:assert/strict";
import {byAttribute, Fixture, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

const probeAttribute = "data-probe";

/** One application on an empty home, for its page alone. */
class StartedApplication extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        this.application = await this.startApplication({home: this.createHome()});
    }
}

new Suite("Page").define((suite) => {
    suite.test(StartedApplication, "an element is found by an attribute value of any characters", async (fixture) => {
        const {page} = fixture.application;
        const values = ["plain", 'quo"te', "back\\slash", "line\nbreak", "tab\there", "bra]ck[et", "ünï 漢"];
        await page.evaluate(`for (const value of ${JSON.stringify(values)})
            document.body.appendChild(document.createElement("i")).setAttribute("${probeAttribute}", value);`);

        for (const value of values)
            assert.deepEqual(await page.element(byAttribute(probeAttribute, value)).attributes(probeAttribute), [value]);
    });
});
