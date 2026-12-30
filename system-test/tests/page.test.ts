import assert from "node:assert/strict";
import {byAttribute, Fixture, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

const probeAttribute = "data-probe";
/** Two buttons below each other, on top of everything, that record in __clicked what is clicked. */
const addButtons = `(() => {
    globalThis.__clicked = [];
    const holder = document.createElement("div");
    holder.id = "probe-buttons";
    holder.style.cssText = "position: fixed; left: 100px; top: 100px; z-index: 2147483647";
    for (const name of ["upper", "lower"]) {
        const button = document.createElement("button");
        button.setAttribute("${probeAttribute}", name);
        button.style.cssText = "display: block; width: 100px; height: 40px";
        button.addEventListener("click", () => globalThis.__clicked.push(name));
        holder.append(button);
    }
    document.body.append(holder);
})()`;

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

    suite.test(StartedApplication, "what the frontend throws is a breakage that fails the test", async (fixture) => {
        const {application} = fixture;
        assert.deepEqual(application.breakages, []);

        await application.page.evaluate(`setTimeout(() => { throw new Error("thrown on purpose"); }, 0)`);
        await application.page.evaluate("new Promise((resolve) => setTimeout(resolve, 0))");

        assert.throws(() => fixture.refuseBrokenApplications(), /its frontend threw: Error: thrown on purpose/);
        // Taken, so this test does not fail for it.
        assert.equal(application.takeBreakages().length, 1);
        assert.deepEqual(application.breakages, []);
    });

    suite.test(StartedApplication, "a click waits for the end of an animation that has not moved the element yet", async (fixture) => {
        const {page} = fixture.application;
        await page.evaluate(addButtons);
        // Stays where it is for the first half, far longer than the frames a click looks at, then jumps.
        await page.evaluate(`document.getElementById("probe-buttons").animate(
            [{transform: "none"}, {transform: "translateY(200px)"}],
            {duration: 1000, easing: "steps(2, jump-none)", fill: "forwards"},
        ).addEventListener("finish", () => { globalThis.__animationEnded = true; })`);

        await page.element(byAttribute(probeAttribute, "lower")).click();

        assert.equal(await page.evaluate("globalThis.__animationEnded"), true);
        assert.deepEqual(await page.evaluate("globalThis.__clicked"), ["lower"]);
    });

    suite.test(StartedApplication, "an endless animation does not keep an element from being clicked", async (fixture) => {
        const {page} = fixture.application;
        await page.evaluate(addButtons);
        await page.evaluate(`void document.getElementById("probe-buttons").animate(
            [{opacity: 1}, {opacity: 0.5}],
            {duration: 1000, iterations: Infinity},
        )`);

        await page.element(byAttribute(probeAttribute, "lower")).click();

        assert.deepEqual(await page.evaluate("globalThis.__clicked"), ["lower"]);
    });

    suite.test(StartedApplication, "a click reaches the element that moved after it was looked up, and nothing else", async (fixture) => {
        const {page} = fixture.application;
        await page.evaluate(addButtons);
        // The move of the mouse is the last thing before the press: the upper button is where the lower one was then.
        await page.evaluate(`addEventListener("mousemove", () => {
            document.getElementById("probe-buttons").style.top = "140px";
        }, {once: true, capture: true})`);

        await page.element(byAttribute(probeAttribute, "lower")).click();

        assert.deepEqual(await page.evaluate("globalThis.__clicked"), ["lower"]);
    });
});
