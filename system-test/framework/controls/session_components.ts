// The panels of a session. A session has those its layout contains, the accessors of Session resolve null for the
// others. So far they say little more than that the panel is there, they are the places for what tests need next.
import type {PageElement, WaitOptions} from "../page.ts";
import type {Session} from "./sessions.ts";

const transferLimitId = "transfer-limit";
const transferLimitButtonId = "transfer-limit-button";
const transferLimitSwitchId = "transfer-limit-switch";
const enabledAttribute = "data-test-enabled";
/** On the file explorer once its remote side shows a listing, the first one arrives a moment after the session opened. */
const remoteListedAttribute = "data-test-remote-listed";

export class SessionComponent {
    readonly session: Session;
    /** The root element of the panel, for what the component does not cover yet. */
    readonly element: PageElement;

    constructor(session: Session, element: PageElement) {
        this.session = session;
        this.element = element;
    }
}

/** One terminal of a session: of the SSH connection, or of a local shell. */
export class Terminal extends SessionComponent {
    /** Names the channel of the terminal towards the backend, unique in the application. */
    readonly channelId: string;

    constructor(session: Session, element: PageElement, channelId: string) {
        super(session, element);
        this.channelId = channelId;
    }
}

/** The file explorer with its local and, for a server, its remote side. */
export class FileGrid extends SessionComponent {
    /** Waits until the remote side shows a listing: its first one, of the home directory, unless a test went on. */
    waitForRemoteListing(options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(remoteListedAttribute, true, options);
    }
}

/** The transfer rate limit in the header of the operation queue: its button and the popup it opens. */
export class TransferLimit {
    readonly element: PageElement;

    constructor(queue: PageElement) {
        this.element = queue.byTestId(transferLimitId);
    }

    /** Whether the limit is switched on. */
    isOn(options: WaitOptions = {}): Promise<boolean> {
        return this.element.hasAttribute(enabledAttribute, options);
    }

    /** Waits until the limit is switched on, or off. */
    waitForOn(expected: boolean, options: WaitOptions = {}): Promise<void> {
        return this.element.waitForAttribute(enabledAttribute, expected, options);
    }

    /** What the button says: the limited directions with their rates, or that the limit is off. */
    async text(options: WaitOptions = {}): Promise<string> {
        return (await this.element.byTestId(transferLimitButtonId).attribute("title", options)) ?? "";
    }

    /** The switch of the popup, there to click while the popup is open. */
    switch(): PageElement {
        return this.element.byTestId(transferLimitSwitchId);
    }

    /** Opens the popup with the button and clicks its switch. The popup stays open. */
    async toggle(options: WaitOptions = {}): Promise<void> {
        await this.element.byTestId(transferLimitButtonId).click(options);
        await this.switch().click(options);
    }
}

/** The queue of transfers and other file operations. */
export class OperationQueue extends SessionComponent {
    get transferLimit(): TransferLimit {
        return new TransferLimit(this.element);
    }
}

/** The File Tracking panel. */
export class FileTracking extends SessionComponent {}

/** The command history. */
export class CommandHistory extends SessionComponent {}

/** The command snippets. */
export class CommandSnippets extends SessionComponent {}
