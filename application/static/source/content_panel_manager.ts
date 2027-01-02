import {
    ContentPanel, DocumentPlacement, isServerTerminal, LayoutPurpose, PanelFactories, PanelView, TerminalIds
} from './content_panel';
import { DocumentTitle } from './content_panels/document_tab';
import {
    DockPanel,
    Widget,
    TabBar,
    Title
} from '@lumino/widgets';
import { NuiWidget } from './content_panels/nui_widget';
import { ChannelId } from './ids.ts';
import { PanelTitleKey, panelTitles } from './content_panels/panel_titles';
import { FileTrackingAttention } from './content_panels/file_tracking';

interface addPanelArguments {
    host: HTMLElement;
    id: string;
    engineType: string;
    layoutString: string;
    terminalFactory: () => HTMLElement;
    terminalDelete: (terminalId: string | undefined) => any;
    localShellFactory: (shellName: string) => HTMLElement;
    localShellDelete: (terminalId: string | undefined) => any;
    fileExplorerFactory: () => HTMLElement;
    fileExplorerDelete: () => any;
    operationQueueFactory: () => HTMLElement;
    operationQueueDelete: () => any;
    sessionOptionsFactory: () => HTMLElement;
    sessionOptionsDelete: () => any;
    fileTrackingFactory: () => HTMLElement;
    fileTrackingDelete: () => any;
    /** Called when the user activates the File Tracking tab; optional. */
    fileTrackingActivated?: () => any;
    commandHistoryFactory: () => HTMLElement;
    commandHistoryDelete: () => any;
    commandSnippetsFactory: () => HTMLElement;
    commandSnippetsDelete: () => any;
    documentFactory: (documentId: string) => { node: HTMLElement; title: DocumentTitle } | undefined;
    documentDelete: (documentId: string) => any;
    documentCloseRequest: (documentId: string) => any;
    openAddContextMenu: (id: string | undefined) => void;
}

/** A tab area of a panel's dock. */
interface TabArea {
    panelId: string;
    tabBar: TabBar<Widget>;
}

/** The current tab of a dock, for the close tab shortcut. */
interface CurrentTab {
    layoutId: string;
    /** Whether the tab has a ×. */
    closable: boolean;
}

/** What takes the keyboard in the view of a tab: the input of its terminal or editor. */
const keyboardInput = '.xterm-helper-textarea, .monaco-editor textarea, .monaco-editor .native-edit-context';

/** How many frames focusWhenShown waits, terminals and editors are made some frames after their tab. */
const focusFrames = 60;

/**
 * Focuses the terminal or editor in node once it is there, unless something else has the focus by then.
 *
 * @param evenFromDialog Takes the focus from the reconnect dialog too, which has it when it opens.
 */
function focusWhenShown(node: HTMLElement, evenFromDialog: boolean) {
    const before = document.activeElement;
    let framesLeft = focusFrames;
    const mayFocus = (active: Element | null) =>
        active === before || active === document.body || (evenFromDialog && active?.closest('dialog') != null);
    const tryToFocus = () => {
        if (!mayFocus(document.activeElement))
            return;
        const input = node.querySelector<HTMLElement>(keyboardInput);
        if (input !== null && input.offsetParent !== null)
            return input.focus();
        if (--framesLeft > 0)
            requestAnimationFrame(tryToFocus);
    };
    requestAnimationFrame(tryToFocus);
}

/**
 * Registry of ContentPanel instances, one per Session. The manager holds no
 * per-session state of its own — everything (factories, dock, open-add
 * callback) lives on the ContentPanel so sessions never leak into each
 * other.
 *
 * The only cross-panel bookkeeping is `lastAddRequest`, a short-lived pair
 * recording "user just clicked the + button in panel X; when the popup menu
 * resolves, fabricate whatever they chose into X's dock". It's cleared on
 * fulfilment and only one such request can be pending at a time anyway.
 */
class ContentPanelManager {
    private panels: Map<string, ContentPanel> = new Map();
    private lastAddRequest: { panelId: string; widget: TabBar<Widget> } | undefined;
    /** File Tracking attention sent before its panel was added, applied by addPanel. */
    private pendingFileTrackingAttention: Map<string, FileTrackingAttention> = new Map();
    /** The tab area the user last worked in, see currentTab. */
    private lastTabArea: TabArea | undefined;
    private typingHadFocusLast = false;

    constructor() {
        const note = (event: Event) => this.noteTabAreaOf(event.target);
        document.addEventListener('pointerdown', note, true);
        document.addEventListener('focusin', note, true);
        document.addEventListener('focusin', this.noteTypingFocus, true);
    }

    addPanel(args: addPanelArguments): boolean {
        if (!args) {
            console.error("No arguments provided to addPanel");
            return false;
        }
        if (!args.host) {
            console.error("No host provided to addPanel");
            return false;
        }
        if (!args.id) {
            console.error("No id provided to addPanel");
            return false;
        }
        if (!args.terminalFactory || !args.terminalDelete ||
            !args.localShellFactory || !args.localShellDelete ||
            !args.fileExplorerFactory || !args.fileExplorerDelete ||
            !args.operationQueueFactory || !args.operationQueueDelete ||
            !args.sessionOptionsFactory || !args.sessionOptionsDelete ||
            !args.fileTrackingFactory || !args.fileTrackingDelete ||
            !args.commandHistoryFactory || !args.commandHistoryDelete ||
            !args.commandSnippetsFactory || !args.commandSnippetsDelete ||
            !args.documentFactory || !args.documentDelete || !args.documentCloseRequest ||
            !args.openAddContextMenu) {
            console.error("Missing one function argument to addPanel");
            return false;
        }

        const factories: PanelFactories = {
            terminalFactory: args.terminalFactory,
            terminalDelete: args.terminalDelete,
            localShellFactory: args.localShellFactory,
            localShellDelete: args.localShellDelete,
            fileExplorerFactory: args.fileExplorerFactory,
            fileExplorerDelete: args.fileExplorerDelete,
            operationQueueFactory: args.operationQueueFactory,
            operationQueueDelete: args.operationQueueDelete,
            sessionOptionsFactory: args.sessionOptionsFactory,
            sessionOptionsDelete: args.sessionOptionsDelete,
            fileTrackingFactory: args.fileTrackingFactory,
            fileTrackingDelete: args.fileTrackingDelete,
            fileTrackingActivated: args.fileTrackingActivated,
            commandHistoryFactory: args.commandHistoryFactory,
            commandHistoryDelete: args.commandHistoryDelete,
            commandSnippetsFactory: args.commandSnippetsFactory,
            commandSnippetsDelete: args.commandSnippetsDelete,
            documentFactory: args.documentFactory,
            documentDelete: args.documentDelete,
            documentCloseRequest: args.documentCloseRequest,
        };

        const panelId = args.id;
        const onAddRequested = (_sender: DockPanel, widget: TabBar<Widget>) => {
            try {
                const addSelector = (TabBar as any).addButtonSelector || TabBar.addButtonSelector;
                const addButton = widget.node.querySelector(addSelector) as HTMLElement | null;
                if (!addButton) {
                    console.error("Could not find add button in tab bar");
                    return;
                }
                if (!addButton.id) {
                    const newId = (globalThis as any).generateId() as string;
                    addButton.id = `add_button_${newId}`;
                }
                this.lastAddRequest = { panelId, widget };
                args.openAddContextMenu(addButton.id);
            } catch (e) {
                console.error(e);
            }
        };

        const panel = new ContentPanel(
            panelId,
            args.engineType,
            args.layoutString,
            factories,
            args.openAddContextMenu,
            onAddRequested,
        );

        try {
            panel.attach(args.host);
        }
        catch (e) {
            console.error(e);
            console.log(JSON.stringify(e));
            return false;
        }

        this.panels.set(panelId, panel);
        const pendingAttention = this.pendingFileTrackingAttention.get(panelId);
        if (pendingAttention !== undefined) {
            this.pendingFileTrackingAttention.delete(panelId);
            panel.setFileTrackingAttention({ ...pendingAttention, pulse: false });
        }
        return true;
    }

    removePanel = (id: string) => {
        this.pendingFileTrackingAttention.delete(id);
        const panel = this.panels.get(id);
        if (!panel) return;
        try {
            panel.detach();
        } catch (e) {
            console.error(`[contentPanelManager] removePanel: panel.detach threw for ${id}`, e);
            throw e;
        }
        this.panels.delete(id);
        if (this.lastTabArea?.panelId === id)
            this.lastTabArea = undefined;
        if (this.lastAddRequest && this.lastAddRequest.panelId === id) {
            this.lastAddRequest = undefined;
        }
    }

    getPanelById(id: string): ContentPanel | undefined {
        return this.panels.get(id);
    }

    /**
     * Kept for backwards compatibility with older callers that expected the
     * Lumino DockPanel directly. New code should prefer getPanelById and go
     * through ContentPanel's typed API.
     */
    getDockPanelById(id: string): DockPanel | undefined {
        return this.panels.get(id)?.dock;
    }

    getPanelLayout(id: string, purpose: LayoutPurpose): any | undefined {
        return this.panels.get(id)?.saveLayout(purpose);
    }

    /** What restorePanelView shows again in the panel that replaces this one. */
    panelView = (id: string): PanelView | undefined => this.panels.get(id)?.view(this.currentTitle(id)?.owner);

    /**
     * Shows view in the panel made from the layout of the panel it was taken from. The tab that had the
     * keyboard focus takes it again once it is on the screen. A terminal of the server leaves it to the reconnect
     * dialog: Enter closes the session in a terminal without a server, and the user may be typing a command.
     */
    restorePanelView = (id: string, view: PanelView) => {
        const widgets = this.panels.get(id)?.restoreView(view);
        if (widgets === undefined)
            return;
        const lastUsed = view.lastUsed === undefined ? undefined : widgets[view.lastUsed];
        if (lastUsed !== undefined)
            this.noteTypingIn(lastUsed.node);
        const focused = view.focused === undefined ? undefined : widgets[view.focused];
        if (focused !== undefined)
            focusWhenShown(focused.node, !isServerTerminal(focused));
    }

    terminalIds = (id: string): TerminalIds | undefined => this.panels.get(id)?.terminalIds();

    addDocumentTab = (panelId: string, documentId: string, placement: DocumentPlacement): boolean => {
        const panel = this.panels.get(panelId);
        if (!panel?.addDocumentTab(documentId, placement))
            return false;
        if (placement.front)
            this.noteTabAreaOf(panel.documentNode(documentId));
        return true;
    }

    closeDocumentTab = (panelId: string, documentId: string): boolean =>
        this.panels.get(panelId)?.closeDocumentTab(documentId) ?? false;

    activateDocumentTab = (panelId: string, documentId: string): boolean => {
        const panel = this.panels.get(panelId);
        if (!panel?.activateDocumentTab(documentId))
            return false;
        this.noteTabAreaOf(panel.documentNode(documentId));
        return true;
    }

    /**
     * The current tab of the tab area the user last worked in, when that area is in the panel's dock. That area is the
     * last one that got a pointer press, the focus or typing (noteTypingIn), in its tab bar or its widgets, or that
     * shows a document the application opened or brought to the front. A press or focus outside every dock forgets it.
     */
    currentTab = (panelId: string): CurrentTab | undefined => {
        const title = this.currentTitle(panelId);
        if (title === undefined || !(title.owner instanceof NuiWidget))
            return undefined;
        return { layoutId: title.owner.layoutId, closable: title.closable };
    }

    /** Closes the current tab of currentTab as its × does. Returns false when there is none. */
    closeCurrentTab = (panelId: string): boolean => {
        const title = this.currentTitle(panelId);
        if (title === undefined)
            return false;
        title.owner.close();
        return true;
    }

    setDocumentTitle = (panelId: string, documentId: string, title: DocumentTitle): boolean =>
        this.panels.get(panelId)?.setDocumentTitle(documentId, title) ?? false;

    /**
     * Completes a pending "+ click → context menu" request by fabricating the
     * chosen widget with the originating panel's factories and inserting it
     * into that panel's dock. The request is cleared even if fabrication
     * fails so subsequent clicks aren't blocked.
     */
    fullfillLastAddRequest = (whatToAdd: string) => {
        const request = this.lastAddRequest;
        this.lastAddRequest = undefined;
        if (!request) {
            console.error("No last add request to fulfill");
            return;
        }
        const panel = this.panels.get(request.panelId);
        if (!panel) {
            console.error(`fullfillLastAddRequest: panel "${request.panelId}" no longer exists`);
            return;
        }
        const component = panel.fabricateComponentFromId(whatToAdd);
        if (!component) {
            console.error(`Could not fabricate component of type ${whatToAdd}`);
            return;
        }
        panel.dock.addWidget(component, { ref: request.widget.titles[0].owner });
    }

    /** Sets the translated tab titles and relabels every open panel. */
    setPanelTitles = (titles: Partial<Record<PanelTitleKey, string>>) => {
        Object.assign(panelTitles, titles);
        for (const panel of this.panels.values())
            panel.relabel();
    }

    /**
     * Shows the File Tracking counts on a panel's dock tab and plays the glow when attention.pulse is set. Called by
     * DockTabAttention. Attention sent before the panel exists is kept for addPanel, without the glow.
     */
    setFileTrackingAttention = (panelId: string, attention: FileTrackingAttention) => {
        const panel = this.panels.get(panelId);
        if (panel) {
            panel.setFileTrackingAttention(attention);
            return;
        }
        if (Number(attention.conflicts) > 0 || Number(attention.failed) > 0)
            this.pendingFileTrackingAttention.set(panelId, attention);
        else
            this.pendingFileTrackingAttention.delete(panelId);
    }

    /** Brings the File Explorer tab of a panel to the front, for Reveal on Server. */
    activateFileExplorer = (panelId: string): boolean => this.panels.get(panelId)?.activateFileExplorer() ?? false;

    /** Remembers whether a terminal or an editor had the focus last, a dialog that takes it for a while aside. */
    private noteTypingFocus = (event: Event) => {
        if (event.target instanceof Element && event.target.closest('dialog') === null)
            this.typingHadFocusLast = event.target.matches(keyboardInput);
    };

    /**
     * Whether a terminal or an editor has the keyboard. One that was hidden meanwhile still counts while nothing but a
     * dialog took the focus: the next of several questions brings its document to the front first. The button that
     * answered the last one still has the focus then.
     */
    isTypingFocused = (): boolean => {
        const focused = document.activeElement;
        if (focused === null || focused === document.body || focused.closest('dialog') !== null)
            return this.typingHadFocusLast;
        return focused.matches(keyboardInput);
    };

    /** Takes the tab area that holds node, where the user typed, as the one the user works in. */
    noteTypingIn = (node: EventTarget | null) => {
        if (!(node instanceof Node))
            return;
        for (const panel of this.panels.values()) {
            const tabBar = panel.tabAreaOf(node);
            if (tabBar !== undefined) {
                this.lastTabArea = { panelId: panel.id, tabBar };
                panel.noteUsed(node);
                return;
            }
        }
    }

    private currentTitle(panelId: string): Title<Widget> | undefined {
        const area = this.lastTabArea;
        if (area === undefined || area.panelId !== panelId)
            return undefined;
        return this.panels.get(panelId)?.currentTitleIn(area.tabBar);
    }

    /**
     * Takes the tab area that holds node as the one the user works in. A node outside every dock forgets it, a node
     * of a dock outside its tab areas (a split handle) keeps it.
     */
    private noteTabAreaOf(node: EventTarget | null | undefined) {
        if (!(node instanceof Node))
            return;
        for (const panel of this.panels.values()) {
            if (!panel.dock.node.contains(node))
                continue;
            const tabBar = panel.tabAreaOf(node);
            if (tabBar !== undefined) {
                this.lastTabArea = { panelId: panel.id, tabBar };
                panel.noteUsed(node);
            }
            return;
        }
        this.lastTabArea = undefined;
    }

    renameTerminalById = (panelId: string, channelId: ChannelId, title: string) => {
        const panel = this.panels.get(panelId);
        if (!panel) {
            console.error(`renameTerminalById: no panel found for id ${panelId}`);
            return;
        }
        if (!panel.renameTerminal(channelId, title)) {
            console.error(`renameTerminalById: could not find terminal widget with channel id ${channelId}`);
        }
    }

    closeTerminalByNode = (panelId: string, node: HTMLElement) => {
        const panel = this.panels.get(panelId);
        if (!panel) {
            console.error(`closeTerminalByNode: no panel found for id ${panelId}`);
            return;
        }
        if (!panel.closeTerminalByNode(node)) {
            console.error('closeTerminalByNode: could not find terminal widget to close');
        }
    }

    closeTerminalById = (panelId: string, channelId: ChannelId) => {
        const panel = this.panels.get(panelId);
        if (!panel) {
            console.error(`closeTerminalById: no panel found for id ${panelId}`);
            return;
        }
        if (!panel.closeTerminalById(channelId)) {
            console.error(`closeTerminalById: could not find terminal widget with channel id ${channelId}`);
        }
    }
};
export { ContentPanelManager };