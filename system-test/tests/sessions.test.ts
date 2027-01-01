import assert from "node:assert/strict";
import {assertSameItems, byTestId, Fixture, shellSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application} from "../framework/index.ts";

/** One application with two local shells in its settings. They need no server. */
class ApplicationWithShells extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["laptop"] = shellSession();
            configuration.sessions["workstation"] = shellSession();
        });
        this.application = await this.startApplication({home});
    }
}

/** One application whose settings open a session with the start and offer another one. */
class ApplicationWithStartupSession extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        const home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions["laptop"] = shellSession();
            configuration.sessions["workstation"] = {...shellSession(), startupSession: true};
        });
        this.application = await this.startApplication({home});
    }
}

new Suite("Sessions").define((suite) => {
    suite.test(ApplicationWithShells, "no session is open after the start", async (fixture) => {
        assert.deepEqual(await fixture.application.sessions.list(), []);
    });

    suite.test(ApplicationWithShells, "connecting opens the selected session configuration", async (fixture) => {
        const {application} = fixture;
        await application.sessionConfigurations.select("workstation");
        const session = await application.connect();
        assert.equal(session.name, "workstation");
        assert.equal(await session.state(), "open");
        assert.equal(await session.isSelected(), true);
    });

    suite.test(ApplicationWithShells, "the open sessions are listed", async (fixture) => {
        const {application} = fixture;
        const laptop = await application.connect();
        await application.sessionConfigurations.select("workstation");
        const workstation = await application.connect();

        const sessions = await application.sessions.list();
        assertSameItems(sessions.map(({id, name}) => [id, name]), [[laptop.id, "laptop"], [workstation.id, "workstation"]]);
        assert.equal(await laptop.isSelected(), false);
        assert.equal(await workstation.isSelected(), true);
    });

    suite.test(ApplicationWithShells, "one session configuration opens any number of sessions", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();
        assert.notEqual(first.id, second.id);
        assert.equal((await application.sessions.list()).length, 2);
    });

    suite.test(ApplicationWithShells, "a session is brought to the front", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();
        const third = await application.connect();
        await second.select();
        assert.deepEqual([await first.isSelected(), await second.isSelected(), await third.isSelected()], [false, true, false]);
        await first.select();
        assert.deepEqual([await first.isSelected(), await second.isSelected(), await third.isSelected()], [true, false, false]);
    });

    suite.test(ApplicationWithShells, "a click on a tab counts when the titles change while the button is down", async (fixture) => {
        const {application} = fixture;
        const {page} = application;
        // The tab of a local shell gets its title with the answer of this call.
        const titleQueries = await page.holdBackendCalls("ProcessStore::ptyProcesses");
        const first = await application.connect();
        const second = await application.connect();
        await titleQueries.waitForHeld(2);
        assert.equal(await second.isSelected(), true);

        const [firstTab] = await page.byTestId("session-tabs").element(".script-nui-tab").boxes();
        const x = firstTab.x + firstTab.width / 2;
        const y = firstTab.y + firstTab.height / 2;
        await page.mouseDownAt(x, y);
        await titleQueries.release();
        for (const session of [first, second])
            await page.waitFor(`${session.element.lookup()}.getAttribute("data-test-title").includes("/bin/bash")`, "the title of the shell");
        await page.mouseUpAt(x, y);

        await first.element.waitForAttribute("data-test-selected", true);
    });

    suite.test(ApplicationWithShells, "a click on a tab counts when another tab is closed while the button is down", async (fixture) => {
        const {application} = fixture;
        const {page} = application;
        const first = await application.connect();
        const second = await application.connect();
        const third = await application.connect();
        const tabs = page.byTestId("session-tabs").element(".script-nui-tab");
        for (const session of [first, second, third])
            await page.waitFor(`${session.element.lookup()}.getAttribute("data-test-title").includes("/bin/bash")`, "the title of the shell");

        const [firstTab] = await tabs.boxes();
        const x = firstTab.x + firstTab.width / 2;
        const y = firstTab.y + firstTab.height / 2;
        await page.mouseDownAt(x, y);
        await page.evaluate(`${tabs.at(1).lookup()}.querySelector("button").click()`);
        await second.waitUntilGone();
        await tabs.waitForCount(2);
        await page.mouseUpAt(x, y);

        await first.element.waitForAttribute("data-test-selected", true);
    });

    suite.test(ApplicationWithShells, "a tab is dragged to its new place after another one was closed", async (fixture) => {
        const {application} = fixture;
        const {page} = application;
        const first = await application.connect();
        const second = await application.connect();
        const third = await application.connect();
        const tabs = page.byTestId("session-tabs").element(".script-nui-tab");
        await first.end();
        await tabs.waitForCount(2);

        await page.evaluate(`(() => {
            const target = ${tabs.at(0).lookup()};
            const dragged = ${tabs.at(1).lookup()};
            const clientX = target.getBoundingClientRect().left + 1;
            const dataTransfer = new DataTransfer();
            const send = (element, type) =>
                element.dispatchEvent(new DragEvent(type, {bubbles: true, cancelable: true, clientX, dataTransfer}));
            send(dragged, "dragstart");
            send(target, "dragover");
            send(target, "drop");
        })()`);

        await second.select();
        await tabs.at(0).click();
        await third.element.waitForAttribute("data-test-selected", true);
        await tabs.at(1).click();
        await second.element.waitForAttribute("data-test-selected", true);
    });

    suite.test(ApplicationWithShells, "ending a session removes it", async (fixture) => {
        const {application} = fixture;
        const session = await application.connect();
        await session.end();
        assert.equal(await session.exists(), false);
        assert.deepEqual(await application.sessions.list(), []);
    });

    suite.test(ApplicationWithShells, "ending one of two sessions keeps the other", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();
        await second.end();
        assert.deepEqual((await application.sessions.list()).map((session) => session.id), [first.id]);
    });

    suite.test(ApplicationWithShells, "ending the shown session shows another one", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();
        const third = await application.connect();

        await first.select();
        await first.end();
        assert.deepEqual([await second.isSelected(), await third.isSelected()], [true, false]);

        await third.select();
        await third.end();
        assert.equal(await second.isSelected(), true);
    });

    suite.test(ApplicationWithShells, "ending two sessions at once keeps the third and shows it", async (fixture) => {
        const {application} = fixture;
        const first = await application.connect();
        const second = await application.connect();
        const third = await application.connect();
        await first.select();

        // Both clicks in one task of the page: the second session is ended while the first still shuts down.
        await application.page.evaluate(`(() => {
            const endSession = document.querySelector(${JSON.stringify(byTestId("end-session"))});
            endSession.click();
            endSession.click();
        })()`);
        await first.element.waitForCount(0);
        await second.element.waitForCount(0);

        assert.deepEqual((await application.sessions.list()).map((session) => session.id), [third.id]);
        assert.equal(await third.isSelected(), true);
    });

    suite.test(ApplicationWithStartupSession, "a connect right after the start resolves its own session", async (fixture) => {
        const {application} = fixture;
        const session = await application.connect();
        assert.equal(session.name, "laptop");
        assertSameItems((await application.sessions.list()).map((open) => open.name), ["workstation", "laptop"]);
    });

    suite.test(ApplicationWithShells, "a local shell has a terminal, files, history and snippets", async (fixture) => {
        const session = await fixture.application.connect();
        const terminals = await session.terminals();
        assert.equal(terminals.length, 1);
        assert.notEqual(terminals[0]!.channelId, "");
        assert.notEqual(await session.fileGrid(), null);
        assert.notEqual(await session.commandHistory(), null);
        assert.notEqual(await session.commandSnippets(), null);
    });

    suite.test(ApplicationWithShells, "a local shell has an operation queue and no file tracking", async (fixture) => {
        const session = await fixture.application.connect();
        assert.notEqual(await session.operationQueue(), null);
        assert.equal(await session.fileTracking(), null);
    });
});
