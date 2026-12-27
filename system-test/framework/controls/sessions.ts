// The open sessions of an application and what a test does with one of them.
import {byAttribute, byTestId} from "../page.ts";
import type {PageElement, PageOwner, WaitOptions} from "../page.ts";
import {CommandHistory, CommandSnippets, FileGrid, FileTracking, OperationQueue, SessionComponent, Terminal} from "./session_components.ts";

/** A connect includes the login on a server. */
export const defaultConnectTimeoutMilliseconds = 15_000;
/** A session that ends waits for its shell to exit, which shellSession() gives 5 s before it is killed. */
export const defaultEndTimeoutMilliseconds = 15_000;

const sessionId = "session";
const sessionAreaId = "session-area";
const sessionTabsId = "session-tabs";
const connectButtonId = "connect";
const endSessionButtonId = "end-session";
const reconnectButtonId = "reconnect";
const cancelReconnectButtonId = "cancel-reconnect";
const terminalId = "terminal";
const fileGridId = "file-explorer";
const operationQueueId = "operation-queue";
const fileTrackingId = "file-tracking";
const commandHistoryId = "command-history";
const commandSnippetsId = "command-snippets";

const idAttribute = "data-test-session-id";
const nameAttribute = "data-test-name";
const titleAttribute = "data-test-title";
const selectedAttribute = "data-test-selected";
const stateAttribute = "data-test-state";
const connectionLostAttribute = "data-test-connection-lost";
/** How many sessions were asked for and are not in the page yet: the frontend loads the settings first. */
const onTheirWayAttribute = "data-test-sessions-on-their-way";
/** How many documents the editor holds, in all sessions. */
const documentCountAttribute = "data-test-documents";
/** The frontend sets it on a terminal once its channel exists. */
const channelIdAttribute = "data-channelid";
const openState = "open";
/** The tab component renders one of these per tab, it is not part of the application's own code. */
const tabSelector = ".script-nui-tab";
/** The tab component marks the tab of the session that is shown with this class. */
const selectedTabClass = "selected";

/** "opening" until the login is through and the panels are there. A session that fails to open is removed. */
export type SessionState = "opening" | "open";

type ComponentClass<Component extends SessionComponent> = new (session: Session, element: PageElement) => Component;

export class Sessions {
    private readonly owner: PageOwner;

    constructor(owner: PageOwner) {
        this.owner = owner;
    }

    /** All sessions, also those that are still opening. */
    async list(): Promise<Session[]> {
        // One look at the page: a session that leaves between two would give the others the wrong names.
        const found = await this.owner.page.evaluate<Array<{id: string | null; name: string | null}>>(
            `__systemTest.resolveAll({css: ${JSON.stringify(byTestId(sessionId))}}).map((element) => ({
                id: element.getAttribute("${idAttribute}"),
                name: element.getAttribute("${nameAttribute}"),
            }))`,
        );
        return found.map(({id, name}) => new Session(this.owner, id ?? "", name ?? ""));
    }

    /**
     * Connects to the selected session configuration with the toolbar and resolves the session once it is open.
     * Rejects when it does not open in time, with the dialogs that are open then.
     */
    async connect(options: WaitOptions = {}): Promise<Session> {
        const session = await this.beginConnect(options);
        await session.waitUntilOpen(options);
        return session;
    }

    /**
     * Connects like connect(), but resolves the session as soon as it is in the page: it is usually still opening
     * then, and it is gone again when it fails to open.
     */
    async beginConnect(options: WaitOptions = {}): Promise<Session> {
        const known = await this.idsOnceNoneIsOnItsWay(options);
        await this.owner.page.byTestId(connectButtonId).click(options);
        const added = await this.owner.page.waitFor<{id: string; name: string}>(
            `(() => {
                const known = ${JSON.stringify(known)};
                const added = __systemTest
                    .resolveAll({css: ${JSON.stringify(byTestId(sessionId))}})
                    .find((element) => !known.includes(element.getAttribute("${idAttribute}")));
                if (!added)
                    return null;
                return {id: added.getAttribute("${idAttribute}"), name: added.getAttribute("${nameAttribute}")};
            })()`,
            "a new session to be in the page",
            options,
        );
        return new Session(this.owner, added.id, added.name);
    }

    /** Waits until the editor holds that many documents, in all sessions together. */
    waitForDocumentCount(count: number, options: WaitOptions = {}): Promise<void> {
        return this.owner.page.byTestId(sessionAreaId).waitForAttribute(documentCountAttribute, String(count), options);
    }

    /**
     * The ids of all sessions, read once none is on its way any more, such as one that opens with the start. A
     * session that appears after this look was asked for after it.
     */
    private idsOnceNoneIsOnItsWay(options: WaitOptions): Promise<string[]> {
        return this.owner.page.waitFor<string[]>(
            `(() => {
                const area = __systemTest.first({css: ${JSON.stringify(byTestId(sessionAreaId))}});
                if (area.getAttribute("${onTheirWayAttribute}") !== "0")
                    return null;
                return __systemTest
                    .resolveAll({css: ${JSON.stringify(byTestId(sessionId))}})
                    .map((element) => element.getAttribute("${idAttribute}"));
            })()`,
            "every session that was asked for to be in the page",
            options,
        );
    }
}

export class Session {
    /** Names the session for as long as it is open, unique in the application. */
    readonly id: string;
    /** The name of the session configuration it was opened from. */
    readonly name: string;
    /** The application the session is in. */
    readonly owner: PageOwner;

    constructor(owner: PageOwner, id: string, name: string) {
        this.owner = owner;
        this.id = id;
        this.name = name;
    }

    /** The root element of the session, for what the session does not cover yet. */
    get element(): PageElement {
        return this.owner.page.byTestId(sessionId, {"session-id": this.id});
    }

    /** Whether the session is still there. An ended session and one that failed to open are gone. */
    exists(): Promise<boolean> {
        return this.element.exists();
    }

    async state(): Promise<SessionState> {
        return (await this.element.attribute(stateAttribute)) as SessionState;
    }

    /**
     * The title of its tab right now. Sessions of one session configuration may share it. A session on a server
     * starts with its name and gets its title a moment after it opened, waitForTitle() waits for that.
     */
    async title(): Promise<string> {
        return (await this.element.attribute(titleAttribute)) ?? "";
    }

    /** Waits until the tab of the session has the title. */
    waitForTitle(title: string, options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(titleAttribute, title, options);
    }

    /** Whether it is the session the application shows. */
    isSelected(): Promise<boolean> {
        return this.element.hasAttribute(selectedAttribute);
    }

    /**
     * Brings the session to the front with its tab. The tabs carry nothing that names their session, so this tries
     * them: first the tab at the place of the session, which is its tab unless tabs were dragged, then the others.
     */
    async select(options: WaitOptions = {}): Promise<void> {
        if (await this.isSelected())
            return;
        const tabs = this.owner.page.byTestId(sessionTabsId).element(tabSelector);
        const own = await this.position();
        const others = Array.from({length: await tabs.count()}, (_, index) => index).filter((index) => index !== own);
        for (const index of [own, ...others]) {
            await tabs.at(index).click(options);
            await tabs.at(index).waitForClass(selectedTabClass, options);
            if (await this.isSelected())
                return;
        }
        throw new Error(`no tab brings the session "${this.name}" to the front`);
    }

    /**
     * Brings the session to the front during a drag, which keeps the real mouse for itself: with a DOM click on the
     * tab at the place of the session, so no tab may have been dragged before.
     */
    async selectDuringDrag(options: WaitOptions = {}): Promise<void> {
        const tabs = `${byTestId(sessionTabsId)} ${tabSelector}`;
        await this.owner.page.evaluate(`document.querySelectorAll(${JSON.stringify(tabs)})[${await this.position()}].click()`);
        await this.element.waitForAttribute(selectedAttribute, true, options);
    }

    /** Ends the session with the button of the toolbar and resolves once it is gone. */
    async end(options: WaitOptions = {}): Promise<void> {
        await this.requestEnd(options);
        await this.waitUntilGone(options);
    }

    /** Clicks the button of the toolbar that ends the session, which asks first about unsaved documents. */
    async requestEnd(options: WaitOptions = {}): Promise<void> {
        await this.select(options);
        await this.endButton.click(options);
    }

    /** Closes the session with the × of its tab, which asks first about unsaved documents like requestEnd(). */
    async requestCloseWithTab(options: WaitOptions = {}): Promise<void> {
        await this.select(options);
        await this.owner.page.byTestId(sessionTabsId).element(`${tabSelector}.${selectedTabClass} button`).click(options);
    }

    /** The button of the toolbar that ends the session shown, this one once select() brought it to the front. */
    get endButton(): PageElement {
        return this.owner.page.byTestId(endSessionButtonId);
    }

    /** Waits until the session is gone. */
    waitUntilGone(options: WaitOptions = {}): Promise<void> {
        return this.element.waitForCount(0, {timeoutMilliseconds: options.timeoutMilliseconds ?? defaultEndTimeoutMilliseconds});
    }

    /** Whether the session lost the connection to its server. */
    isConnectionLost(): Promise<boolean> {
        return this.element.hasAttribute(connectionLostAttribute);
    }

    /** Waits until the session noticed that the connection to its server is gone. */
    waitForConnectionLoss(options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(connectionLostAttribute, true, options);
    }

    /** Waits until the session has its server back and is open again. */
    async waitUntilReconnected(options: WaitOptions = {}): Promise<void> {
        const timeoutMilliseconds = options.timeoutMilliseconds ?? defaultConnectTimeoutMilliseconds;
        await this.element.waitForAttribute(connectionLostAttribute, false, {timeoutMilliseconds});
        await this.waitUntilOpen(options);
    }

    /**
     * Starts to reconnect a session that lost its connection, with the button of its dialog. Resolves once the
     * reconnect is under way, not once it came through.
     */
    async reconnect(options: WaitOptions = {}): Promise<void> {
        await this.select(options);
        await this.element.byTestId(reconnectButtonId).click(options);
        await this.element.byTestId(cancelReconnectButtonId).waitForCount(1, options);
    }

    /** Gives up the reconnect that is under way, with the button of the dialog. The session stays as it is, lost. */
    async cancelReconnect(options: WaitOptions = {}): Promise<void> {
        await this.select(options);
        await this.element.byTestId(cancelReconnectButtonId).click(options);
        await this.element.byTestId(reconnectButtonId).waitForCount(1, options);
    }

    /** The terminals of the session, once it is open and each of them has its channel. */
    async terminals(options: WaitOptions = {}): Promise<Terminal[]> {
        await this.waitUntilOpen(options);
        const all = this.element.byTestId(terminalId);
        const selector = JSON.stringify(`${byTestId(sessionId, {"session-id": this.id})} ${byTestId(terminalId)}`);
        await this.owner.page.waitFor(
            `[...document.querySelectorAll(${selector})].every((element) => element.hasAttribute("${channelIdAttribute}"))`,
            `every terminal of the session "${this.name}" to have its channel`,
            options,
        );
        const channelIds = await all.attributes(channelIdAttribute);
        return channelIds.map(
            (channelId) =>
                new Terminal(this, this.element.element(`${byTestId(terminalId)}${byAttribute(channelIdAttribute, channelId ?? "")}`), channelId ?? ""),
        );
    }

    /** The file explorer, null when the session has none. */
    fileGrid(options: WaitOptions = {}): Promise<FileGrid | null> {
        return this.component(FileGrid, fileGridId, options);
    }

    /** The operation queue, null when the session has none. */
    operationQueue(options: WaitOptions = {}): Promise<OperationQueue | null> {
        return this.component(OperationQueue, operationQueueId, options);
    }

    /** The File Tracking panel, null when the session has none. */
    fileTracking(options: WaitOptions = {}): Promise<FileTracking | null> {
        return this.component(FileTracking, fileTrackingId, options);
    }

    /** The command history, null when the session has none. */
    commandHistory(options: WaitOptions = {}): Promise<CommandHistory | null> {
        return this.component(CommandHistory, commandHistoryId, options);
    }

    /** The command snippets, null when the session has none. */
    commandSnippets(options: WaitOptions = {}): Promise<CommandSnippets | null> {
        return this.component(CommandSnippets, commandSnippetsId, options);
    }

    /** Waits until the login is through and the panels are there. A session that fails to open never gets there. */
    waitUntilOpen(options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(stateAttribute, openState, {
            timeoutMilliseconds: options.timeoutMilliseconds ?? defaultConnectTimeoutMilliseconds,
        });
    }

    /** The place of the session among the open sessions, counted from 0. */
    private async position(): Promise<number> {
        const ids = await this.owner.page.byTestId(sessionId).attributes(idAttribute);
        const position = ids.indexOf(this.id);
        if (position === -1)
            throw new Error(`the session "${this.name}" is not open any more`);
        return position;
    }

    private async component<Component extends SessionComponent>(
        componentClass: ComponentClass<Component>,
        testId: string,
        options: WaitOptions,
    ): Promise<Component | null> {
        await this.waitUntilOpen(options);
        const element = this.element.byTestId(testId);
        return (await element.exists()) ? new componentClass(this, element) : null;
    }
}
