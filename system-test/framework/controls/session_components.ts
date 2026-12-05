// The panels of a session. A session has those its layout contains, the accessors of Session resolve null for the
// others. So far they say little more than that the panel is there, they are the places for what tests need next.
import type {PageElement} from "../page.ts";
import type {Session} from "./sessions.ts";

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
export class FileGrid extends SessionComponent {}

/** The queue of transfers and other file operations. */
export class OperationQueue extends SessionComponent {}

/** The File Tracking panel. */
export class FileTracking extends SessionComponent {}

/** The command history. */
export class CommandHistory extends SessionComponent {}

/** The command snippets. */
export class CommandSnippets extends SessionComponent {}
