import { Terminal } from './content_panels/terminal';
import { LocalShellTerminal } from './content_panels/local_shell_terminal';
import { FileExplorer } from './content_panels/file_explorer';
import { OperationQueue } from './content_panels/operation_queue';
import { SessionOptions } from './content_panels/session_options';
import { FileTracking, FileTrackingAttention } from './content_panels/file_tracking';
import { CommandHistory } from './content_panels/command_history';
import { CommandSnippets } from './content_panels/command_snippets';
import { NuiWidget } from './content_panels/nui_widget';
import { DocumentTab, DocumentTitle, documentIdOfLayoutId } from './content_panels/document_tab';
import { badgeDockRenderer } from './content_panels/badge_tab_renderer';
import {
    BoxPanel,
    DockPanel,
    Widget,
    TabBar,
    Title,
    DockLayout
} from '@lumino/widgets';
import { MessageLoop } from '@lumino/messaging';
import { ChannelId } from './ids.ts';

/**
 * Factory / deleter callbacks that come from one specific Session's C++
 * Nui::bind lambdas. These capture that Session's `this`, its
 * FrontendSessionManager, its channelElements vector and layout id — so they
 * are inherently per-session and must NEVER bleed across sessions.
 */
export interface PanelFactories {
    terminalFactory: () => HTMLElement | undefined;
    terminalDelete: (channelId: ChannelId | undefined) => any;
    localShellFactory: (shellName: string) => HTMLElement | undefined;
    localShellDelete: (channelId: ChannelId | undefined) => any;
    fileExplorerFactory: () => HTMLElement | undefined;
    fileExplorerDelete: () => any;
    operationQueueFactory: () => HTMLElement | undefined;
    operationQueueDelete: () => any;
    sessionOptionsFactory: () => HTMLElement | undefined;
    sessionOptionsDelete: () => any;
    fileTrackingFactory: () => HTMLElement | undefined;
    fileTrackingDelete: () => any;
    /** Called when the user activates the File Tracking tab; optional. */
    fileTrackingActivated?: () => any;
    commandHistoryFactory: () => HTMLElement | undefined;
    commandHistoryDelete: () => any;
    commandSnippetsFactory: () => HTMLElement | undefined;
    commandSnippetsDelete: () => any;
    documentFactory: (documentId: string) => { node: HTMLElement; title: DocumentTitle } | undefined;
    documentDelete: (documentId: string) => any;
    /** The user wants to close the tab of a document, C++ closes it with closeDocumentTab when it may go. */
    documentCloseRequest: (documentId: string) => any;
}

/**
 * What a layout is taken for. A layout the user saves has no documents, they belong to this run of the application.
 * The snapshot of a reconnect keeps them in their place.
 */
export type LayoutPurpose = 'saved' | 'snapshot';

/** The names of Persistence::DocumentAnchor. */
export type DocumentAnchor =
    'FileExplorer' | 'Terminal' | 'OperationQueue' | 'FileTracking' | 'CommandHistory' | 'CommandSnippets';

/** The names of Persistence::DocumentPlacementAction. */
export type DocumentPlacementAction = 'Tab' | 'SplitAbove' | 'SplitBelow' | 'SplitLeft' | 'SplitRight';

/** Where a new document tab opens, from the editor options. */
export interface DocumentPlacement {
    anchor: DocumentAnchor;
    action: DocumentPlacementAction;
    /** A new document goes next to the document used last while there is one, else where anchor and action say. */
    nextToLastDocument: boolean;
    front: boolean;
}

/** The tabs of a panel in the order of its layout and what the layout does not keep of them. */
export interface PanelView {
    tabs: {
        layoutId: string;
        /** The title a terminal got from its process, absent while it shows the translated one. */
        title?: string;
    }[];
    /** The tab that holds the keyboard focus, by its place in tabs. */
    focused?: number;
    /** The tab the user worked in last. */
    lastUsed?: number;
}

/** The terminals of a panel in the order of its layout. */
export interface TerminalIds {
    /** Of C++'s TerminalPanel. */
    server: string[];
    /** The channel of each one, null for one that has none yet. */
    localShells: (ChannelId | null)[];
}

/** The widget types of the anchors that name one, the terminal is resolved by ContentPanel. */
const anchorTypes: Partial<Record<DocumentAnchor, new (...args: any[]) => Widget>> = {
    FileExplorer: FileExplorer,
    OperationQueue: OperationQueue,
    FileTracking: FileTracking,
    CommandHistory: CommandHistory,
    CommandSnippets: CommandSnippets,
};

/** The dock insert modes of the split actions. */
const splitModes: Partial<Record<DocumentPlacementAction, DockLayout.InsertMode>> = {
    SplitAbove: 'split-top',
    SplitBelow: 'split-bottom',
    SplitLeft: 'split-left',
    SplitRight: 'split-right',
};

/** A tab area or split area of a layout whose widgets are layout ids. */
type DehydratedArea = any;

export function isServerTerminal(widget: Widget): boolean {
    return widget instanceof Terminal;
}

function isTerminal(widget: Widget): boolean {
    return isServerTerminal(widget) || widget instanceof LocalShellTerminal;
}

/** Sizes as shares of their sum, equal shares when they sum to nothing. */
function shares(sizes: number[]): number[] {
    const total = sizes.reduce((sum, size) => sum + size, 0);
    return sizes.map(size => total > 0 ? size / total : 1 / sizes.length);
}

/**
 * The area without the widgets @p keep refuses, without the tab areas that become empty and with the split areas
 * that keep a single child replaced by it. A split left inside a split of the same orientation gives its children to
 * the outer one, as Lumino would when it restores the layout, with sizes in proportion. Undefined when nothing is
 * left.
 */
function pruneArea(area: DehydratedArea, keep: (layoutId: string) => boolean): DehydratedArea | undefined {
    if (!area)
        return undefined;
    if (area.type === 'tab-area') {
        const widgets: string[] = area.widgets ?? [];
        const current = widgets[area.currentIndex ?? 0];
        const kept = widgets.filter(keep);
        if (kept.length === 0)
            return undefined;
        const currentIndex = current !== undefined && keep(current) ? kept.indexOf(current) : 0;
        return { ...area, widgets: kept, currentIndex };
    }
    if (area.type === 'split-area') {
        const children: DehydratedArea[] = area.children ?? [];
        const sizes: number[] = area.sizes ?? [];
        const keptChildren: DehydratedArea[] = [];
        const keptSizes: number[] = [];
        children.forEach((child, index) => {
            const pruned = pruneArea(child, keep);
            if (pruned === undefined)
                return;
            const size = sizes[index] ?? 1;
            if (pruned.type === 'split-area' && pruned.orientation === area.orientation) {
                const inner = shares(pruned.sizes ?? pruned.children.map(() => 1));
                pruned.children.forEach((grandchild: DehydratedArea, innerIndex: number) => {
                    keptChildren.push(grandchild);
                    keptSizes.push(size * inner[innerIndex]);
                });
                return;
            }
            keptChildren.push(pruned);
            keptSizes.push(size);
        });
        if (keptChildren.length === 0)
            return undefined;
        if (keptChildren.length === 1)
            return keptChildren[0];
        return { ...area, children: keptChildren, sizes: shares(keptSizes) };
    }
    return area;
}

/**
 * A single session's Lumino dock panel tree plus the C++ factories that
 * build its widgets. One ContentPanel per Session — owning all the
 * per-session state that used to live (incorrectly) on the singleton
 * ContentPanelManager.
 *
 * The manager keeps a map of these keyed by layout id; per-session state
 * therefore can't be overwritten when a new session is added.
 */
export class ContentPanel {
    readonly id: string;
    readonly main: BoxPanel;
    readonly dock: DockPanel;
    readonly engineType: string;
    readonly factories: PanelFactories;
    readonly openAddContextMenu: (anchorId: string | undefined) => void;
    /// Observes the host element for size changes so Lumino re-lays-out the
    /// panel. Held on the panel so detach() can disconnect it — otherwise the
    /// observer pins `this.main` alive and keeps stale Nui::bind references
    /// to the owning Session around after close.
    private resizeObserver: ResizeObserver | undefined;
    /** The last attention of the File Tracking tab, for File Tracking widgets created later. */
    private fileTrackingAttention: FileTrackingAttention | undefined;
    /** The terminal the user worked in last, the anchor Terminal of a document placement. */
    private lastTerminal: Widget | undefined;
    /** The terminal or document the user worked in last. */
    private lastTypedIn: Widget | undefined;
    /** The documents the user worked in, the one used last first, where nextToLastDocument puts new documents. */
    private usedDocuments: DocumentTab[] = [];
    /** The documents in the order they were opened or restored, the one opened last last. */
    private openedDocuments: DocumentTab[] = [];
    /** The tab areas the splits of document placements made, by placement, where its next documents go. */
    private documentAreas = new Map<string, TabBar<Widget>>();
    /** The tab areas of documents restored from a snapshot, the first split placement takes one as its area. */
    private restoredDocumentAreas: TabBar<Widget>[] = [];

    constructor(
        id: string,
        engineType: string,
        layoutString: string | undefined,
        factories: PanelFactories,
        openAddContextMenu: (anchorId: string | undefined) => void,
        onAddRequested: (sender: DockPanel, widget: TabBar<Widget>) => void,
    ) {
        this.id = id;
        this.engineType = engineType;
        this.factories = factories;
        this.openAddContextMenu = openAddContextMenu;

        this.main = new BoxPanel({ spacing: 0 });
        this.main.id = 'main_' + id;

        if (layoutString === undefined || layoutString === null || layoutString === "") {
            this.dock = this.makeDefaultDock();
        } else {
            this.dock = this.makeDockFromLayout(layoutString);
            this.restoredDocumentAreas = Array.from(this.dock.tabBars())
                .filter(tabBar => this.holdsOnlyDocuments(tabBar));
        }
        this.dock.id = 'dock_' + id;

        this.dock.addRequested.connect(onAddRequested);
        this.dock.layoutModified.connect(() => this.forgetClosedWidgets());
        this.main.addWidget(this.dock);
    }

    /**
     * Attach the Lumino tree to @p host and start observing its size. Called
     * from ContentPanelManager.addPanel after construction so attach errors
     * propagate cleanly back to C++.
     */
    attach(host: HTMLElement) {
        Widget.attach(this.main, host);
        this.main.update();
        this.resizeObserver = new ResizeObserver(() => {
            this.main.update();
        });
        this.resizeObserver.observe(host);
    }

    /**
     * Builds the widget for a layout id string. Local-shell tabs use the
     * prefixed form `local-shell:<shellName>`; plain strings pick the matching
     * generic panel type. Returns undefined if the factory can't service the
     * request (e.g. the named shell has been removed from settings) — callers
     * drop the widget rather than placing a blank tab.
     */
    fabricateComponentFromId(id: string): Widget | undefined {
        const documentId = documentIdOfLayoutId(id);
        if (documentId !== undefined) {
            const restored = this.makeDocumentTab(documentId);
            if (restored)
                this.openedDocuments.push(restored);
            return restored;
        }
        if (id.startsWith('local-shell:')) {
            const shellName = id.slice('local-shell:'.length);
            const node = this.factories.localShellFactory(shellName);
            if (!node) {
                console.warn(`Dropping local-shell tab for missing shell config "${shellName}"`);
                return undefined;
            }
            return new LocalShellTerminal(
                shellName,
                () => node,
                this.factories.localShellDelete
            );
        }
        switch (id) {
            case 'terminal':
                // FTP sessions have no terminals, a layout saved elsewhere loses them.
                if (this.engineType === 'ftp')
                    return undefined;
                return this.makeTerminal();
            case 'file-explorer':
                return new FileExplorer('FileExplorer', this.factories.fileExplorerFactory, this.factories.fileExplorerDelete);
            case 'operation-queue':
                return new OperationQueue('OperationQueue', this.factories.operationQueueFactory, this.factories.operationQueueDelete);
            case 'session-options':
                return new SessionOptions('SessionOptions', this.factories.sessionOptionsFactory, this.factories.sessionOptionsDelete);
            case 'file-tracking':
                return this.makeFileTracking();
            case 'command-history':
                return new CommandHistory('Command History', this.factories.commandHistoryFactory, this.factories.commandHistoryDelete);
            case 'command-snippets':
                return new CommandSnippets('Command Snippets', this.factories.commandSnippetsFactory, this.factories.commandSnippetsDelete);
            default:
                return undefined;
        }
    }

    /** Undefined when C++ refused the terminal. */
    private makeTerminal(): Terminal | undefined {
        const node = this.factories.terminalFactory();
        return node ? new Terminal('Terminal', () => node, this.factories.terminalDelete) : undefined;
    }

    /** Updates a channel's tab title by channelId. Returns false if not found. */
    renameTerminal(channelId: ChannelId, title: string): boolean {
        for (const widget of this.dock.widgets()) {
            const el = widget.node.querySelector(`.terminal-channel[data-channelid="${channelId}"]`);
            if (el) {
                if (widget instanceof NuiWidget)
                    widget.titleKey = undefined;
                widget.title.label = title;
                widget.title.caption = title;
                return true;
            }
        }
        return false;
    }

    /**
     * Shows the counts on the File Tracking tab and plays its glow when attention.pulse is set. Widgets created later
     * get the counts without the glow.
     */
    setFileTrackingAttention(attention: FileTrackingAttention) {
        this.fileTrackingAttention = attention;
        for (const widget of this.dock.widgets()) {
            if (widget instanceof FileTracking)
                widget.applyAttention(attention);
        }
    }

    /** Brings the first File Explorer tab to the front. Returns false when the panel has none. */
    activateFileExplorer(): boolean {
        for (const widget of this.dock.widgets()) {
            if (widget instanceof FileExplorer) {
                this.dock.selectWidget(widget);
                return true;
            }
        }
        return false;
    }

    /**
     * Opens the tab of a document where placement says: with nextToLastDocument next to the document used last, or the
     * one opened last when none was used, while the session has one; else as the last tab of the anchor's tab area, or
     * in a split of it. After a split the next documents of the same placement join the area it made while it holds
     * tabs. A missing anchor falls back to the file explorer, then to where the dock puts new widgets. Returns false
     * when its view cannot be made.
     */
    addDocumentTab(documentId: string, placement: DocumentPlacement): boolean {
        const tab = this.makeDocumentTab(documentId);
        if (!tab)
            return false;
        try {
            this.placeDocumentTab(tab, placement);
            this.openedDocuments.push(tab);
            if (placement.front)
                this.dock.activateWidget(tab);
            return true;
        } catch (error) {
            // A tab that failed to show is taken away, so the caller closes its document.
            console.error("The tab of a document failed to show", error);
            tab.dispose();
            return false;
        }
    }

    /** Takes the terminal or document node belongs to, in its view or its tab, as the one used last. */
    noteUsed(node: Node) {
        const widget = this.widgetAt(node);
        if (widget instanceof DocumentTab)
            this.usedDocuments = [widget, ...this.usedDocuments.filter(used => used !== widget)];
        else if (widget instanceof Terminal || widget instanceof LocalShellTerminal)
            this.lastTerminal = widget;
        if (widget instanceof DocumentTab || (widget !== undefined && isTerminal(widget)))
            this.lastTypedIn = widget;
    }

    /**
     * The tab area of the dock that holds node, in its tab bar or in one of its widgets. Undefined outside the dock and
     * for a node of the dock outside its tab areas, such as a split handle.
     */
    tabAreaOf(node: Node): TabBar<Widget> | undefined {
        if (!this.dock.node.contains(node))
            return undefined;
        for (const tabBar of this.dock.tabBars()) {
            if (tabBar.node.contains(node) || tabBar.titles.some(title => title.owner.node.contains(node)))
                return tabBar;
        }
        return undefined;
    }

    /** The current tab of a tab area, undefined once the area left the dock. */
    currentTitleIn(tabBar: TabBar<Widget>): Title<Widget> | undefined {
        if (!Array.from(this.dock.tabBars()).includes(tabBar))
            return undefined;
        return tabBar.currentTitle ?? undefined;
    }

    /** The view of a document's tab, undefined when the panel shows no such document. */
    documentNode(documentId: string): HTMLElement | undefined {
        return this.findDocumentTab(documentId)?.node;
    }

    /** Closes the tab of a document without asking. Returns false when the panel shows no such document. */
    closeDocumentTab(documentId: string): boolean {
        const tab = this.findDocumentTab(documentId);
        if (!tab)
            return false;
        tab.closeNow();
        return true;
    }

    /** Brings the tab of a document to the front. Returns false when the panel shows no such document. */
    activateDocumentTab(documentId: string): boolean {
        const tab = this.findDocumentTab(documentId);
        if (!tab)
            return false;
        this.dock.activateWidget(tab);
        return true;
    }

    setDocumentTitle(documentId: string, title: DocumentTitle): boolean {
        const tab = this.findDocumentTab(documentId);
        if (!tab)
            return false;
        tab.setDocumentTitle(title);
        return true;
    }

    /** Re-applies the translated titles to every tab that has no title of its own. */
    relabel() {
        for (const widget of this.dock.widgets()) {
            if (widget instanceof NuiWidget)
                widget.applyTitle();
        }
    }

    /** Closes a channel widget by channelId. Returns false if not found. */
    closeTerminalById(channelId: ChannelId): boolean {
        for (const widget of this.dock.widgets()) {
            const el = widget.node.querySelector(`.terminal-channel[data-channelid="${channelId}"]`);
            if (el) {
                widget.close();
                return true;
            }
        }
        return false;
    }

    /** Closes a channel widget identified by its root DOM node. */
    closeTerminalByNode(node: HTMLElement): boolean {
        for (const widget of this.dock.widgets()) {
            if (widget.node === node) {
                widget.close();
                return true;
            }
        }
        return false;
    }

    /**
     * Returns the current Lumino layout as a serialisable JSON object where
     * widget references are replaced by their layoutId string (so a saved
     * layout can later be rehydrated through fabricateComponentFromId). A layout the user saves leaves the
     * documents out.
     */
    saveLayout(purpose: LayoutPurpose): any {
        const layout = JSON.parse(JSON.stringify(this.dock.saveLayout(), (key, value) => {
            if (key === 'widgets') {
                return value.map((e: any) => e.layoutId);
            }
            return value;
        }));
        if (purpose === 'snapshot')
            return layout;
        return { ...layout, main: pruneArea(layout.main, layoutId => documentIdOfLayoutId(layoutId) === undefined) ?? null };
    }

    /** Whether nothing has the focus, or the reconnect dialog of the session, which goes away with it. */
    private nothingElseHasFocus(): boolean {
        const active = document.activeElement;
        return active === null || active === document.body
            || (active.closest('dialog')?.parentElement?.contains(this.dock.node) ?? false);
    }

    /** What restoreView shows again in a panel made from the layout of this one. */
    view(lastUsed: Widget | undefined): PanelView {
        const widgets = this.nuiWidgets();
        const placeOf = (predicate: (widget: NuiWidget) => boolean) => {
            const place = widgets.findIndex(predicate);
            return place < 0 ? undefined : place;
        };
        return {
            tabs: widgets.map(widget => ({
                layoutId: widget.layoutId,
                title: isTerminal(widget) && widget.titleKey === undefined ? widget.title.label : undefined,
            })),
            focused: this.nothingElseHasFocus()
                ? placeOf(widget => widget === (this.lastTypedIn ?? widgets.find(isTerminal)))
                : placeOf(widget => widget.node.contains(document.activeElement)),
            lastUsed: placeOf(widget => widget === lastUsed),
        };
    }

    /**
     * Gives the tabs their titles of view back. Returns the widgets in the order of view.tabs, undefined for a tab the
     * panel could not restore.
     */
    restoreView(view: PanelView): (NuiWidget | undefined)[] {
        const remaining = this.nuiWidgets();
        return view.tabs.map(tab => {
            const place = remaining.findIndex(widget => widget.layoutId === tab.layoutId);
            if (place < 0)
                return undefined;
            const [widget] = remaining.splice(place, 1);
            if (tab.title !== undefined) {
                widget.titleKey = undefined;
                widget.title.label = tab.title;
                widget.title.caption = tab.title;
            }
            return widget;
        });
    }

    terminalIds(): TerminalIds {
        const dataOf = (widget: NuiWidget) => widget.node.querySelector<HTMLElement>('.terminal-channel')?.dataset;
        const channelOf = (widget: NuiWidget) => (dataOf(widget)?.channelid ?? null) as ChannelId | null;
        const widgets = this.nuiWidgets();
        return {
            server: widgets.filter(widget => widget instanceof Terminal).map(widget => dataOf(widget)?.terminalid ?? ''),
            localShells: widgets.filter(widget => widget instanceof LocalShellTerminal).map(channelOf),
        };
    }

    private nuiWidgets(): NuiWidget[] {
        return Array.from(this.dock.widgets()).filter(widget => widget instanceof NuiWidget) as NuiWidget[];
    }

    /**
     * Tears down the Lumino tree on session close.
     *
     * Dispose is cascading: it detaches every widget from the DOM (firing
     * onAfterDetach → each widget's C++ deleter WHILE the Session is still
     * alive), disconnects all signal handlers, and drops Lumino's internal
     * references. That is critical — just removing the DOM element leaves
     * the widgets alive in JS memory still holding Nui::bind handles for the
     * Session that's about to be destroyed, and any later invocation of
     * those stale handles crashes the WASM runtime with
     * `getWasmTableEntry(index) is not a function`.
     */
    detach() {
        if (this.resizeObserver) {
            this.resizeObserver.disconnect();
            this.resizeObserver = undefined;
        }
        if (!this.main.isDisposed) {
            // Nui's reactive renderer can remove the Session's host div from
            // the DOM before contentPanelManager.removePanel runs.  At that
            // point main thinks it's still attached (isAttached === true) but
            // its node is no longer connected, so Widget.dispose → Widget.detach
            // would throw "Widget is not attached".  Send the detach messages
            // ourselves so child widgets get their onAfterDetach cascade
            // (NuiWidget's deleter relies on it) and the IsAttached flag is
            // cleared, then dispose proceeds without trying to remove an
            // already-removed node.
            if (this.main.isAttached && !this.main.node.isConnected) {
                MessageLoop.sendMessage(this.main, Widget.Msg.BeforeDetach);
                MessageLoop.sendMessage(this.main, Widget.Msg.AfterDetach);
            }
            try {
                this.main.dispose();
            } catch (e) {
                console.error(`[ContentPanel ${this.id}] detach: main.dispose() threw`, e);
                throw e;
            }
        }
    }

    // ── Dock construction ─────────────────────────────────────────────────

    private makeDefaultDock(): DockPanel {
        if (this.engineType === 'ftp')
            return this.makeFileOnlyDock();
        const f = this.factories;
        const term = new Terminal('Terminal', f.terminalFactory, f.terminalDelete);
        const explorer = new FileExplorer('FileExplorer', f.fileExplorerFactory, f.fileExplorerDelete);
        const history = new CommandHistory('Command History', f.commandHistoryFactory, f.commandHistoryDelete);
        const snippets = new CommandSnippets('Command Snippets', f.commandSnippetsFactory, f.commandSnippetsDelete);

        const dock = new DockPanel({
            addButtonEnabled: true,
            renderer: badgeDockRenderer,
        });
        dock.addWidget(term);
        dock.addWidget(explorer, { mode: 'split-right', ref: term });
        dock.addWidget(history, { mode: 'tab-after', ref: explorer });
        dock.addWidget(snippets, { mode: 'tab-after', ref: history });
        if (this.engineType === 'ssh') {
            const queue = new OperationQueue('OperationQueue', f.operationQueueFactory, f.operationQueueDelete);
            const fileTracking = this.makeFileTracking();
            dock.addWidget(queue, { mode: 'split-bottom', ref: term });
            dock.addWidget(fileTracking, { mode: 'tab-after', ref: queue });
        }
        this.applyDefaultSplit(dock);
        // The file explorer stays the visible tab of its area.
        dock.selectWidget(explorer);
        return dock;
    }

    /**
     * The default of a session without terminals: the file explorer on top, the operation queue and File Tracking
     * below it.
     */
    private makeFileOnlyDock(): DockPanel {
        const f = this.factories;
        const explorer = new FileExplorer('FileExplorer', f.fileExplorerFactory, f.fileExplorerDelete);
        const queue = new OperationQueue('OperationQueue', f.operationQueueFactory, f.operationQueueDelete);
        const fileTracking = this.makeFileTracking();

        const dock = new DockPanel({
            addButtonEnabled: true,
            renderer: badgeDockRenderer,
        });
        dock.addWidget(explorer);
        dock.addWidget(queue, { mode: 'split-bottom', ref: explorer });
        dock.addWidget(fileTracking, { mode: 'tab-after', ref: queue });

        const saved = dock.saveLayout();
        const main = saved.main as DockLayout.ISplitAreaConfig;
        if (main)
            main.sizes = [0.65, 0.35];
        dock.restoreLayout(saved);
        dock.selectWidget(queue);
        return dock;
    }

    private makeDockFromLayout(layoutString: string): DockPanel {
        const dehydrated = JSON.parse(layoutString);

        const deserializeArea = (area: any): any => {
            if (!area) return null;

            const type = ((area as any).type as string) || 'unknown';
            if (type === 'unknown' || (type !== 'tab-area' && type !== 'split-area')) {
                console.error(`Attempted to deserialize unknown type: ${type}`);
                return null;
            }

            if (type === 'tab-area') {
                const { currentIndex, widgets } = area;
                const hydrated = {
                    type: 'tab-area',
                    currentIndex: currentIndex || 0,
                    widgets:
                        (widgets &&
                            (widgets.map((widget: any) => this.fabricateComponentFromId(widget))
                                    .filter((widget: any) => !!widget))) || [],
                };

                if (hydrated.currentIndex > hydrated.widgets.length - 1) {
                    hydrated.currentIndex = 0;
                }
                return hydrated;
            }

            if (type === 'split-area') {
                const { orientation, sizes, children } = area;
                const hydrated = {
                    type: 'split-area',
                    orientation,
                    sizes: sizes || [],
                    children:
                        (children &&
                            (children.map((child: any) => deserializeArea(child))
                                     .filter((child: any) => !!child))) || [],
                };
                return hydrated;
            }
        };

        const dock = new DockPanel({
            addButtonEnabled: true,
            renderer: badgeDockRenderer,
        });
        const area = { main: deserializeArea(dehydrated.main) };
        if (area) {
            const dockLayout = dock.layout as DockLayout;
            dockLayout.restoreLayout(area as DockPanel.ILayoutConfig);
        }
        return dock;
    }

    private placeDocumentTab(tab: DocumentTab, placement: DocumentPlacement) {
        const lastDocument = placement.nextToLastDocument ? this.lastDocument() : undefined;
        const lastDocumentArea = lastDocument === undefined ? undefined : this.tabBarOf(lastDocument);
        if (lastDocumentArea !== undefined)
            return this.addAfterLastTab(tab, lastDocumentArea);
        const split = splitModes[placement.action];
        const placementKey = `${placement.anchor} ${placement.action}`;
        const documentArea = split === undefined ? undefined : this.documentAreaOf(placementKey);
        if (documentArea !== undefined)
            return this.addAfterLastTab(tab, documentArea);
        const anchor = this.anchorWidget(placement.anchor) ?? this.findWidget(widget => widget instanceof FileExplorer);
        if (anchor === undefined)
            return this.dock.addWidget(tab);
        if (split === undefined) {
            const anchorArea = this.tabBarOf(anchor);
            if (anchorArea === undefined)
                return this.dock.addWidget(tab);
            return this.addAfterLastTab(tab, anchorArea);
        }
        this.dock.addWidget(tab, { mode: split, ref: anchor });
        const made = this.tabBarOf(tab);
        if (made !== undefined)
            this.documentAreas.set(placementKey, made);
    }

    /** The document used last while the dock shows it, else the one opened last. */
    private lastDocument(): DocumentTab | undefined {
        const inDock = new Set(this.dock.widgets());
        const used = this.usedDocuments.find(tab => inDock.has(tab));
        if (used !== undefined)
            return used;
        return this.openedDocuments.filter(tab => inDock.has(tab)).pop();
    }

    /** Lets go of the terminal, documents and tab areas that left the dock, so closed tabs and their views can go. */
    private forgetClosedWidgets() {
        const inDock = new Set(this.dock.widgets());
        this.usedDocuments = this.usedDocuments.filter(tab => inDock.has(tab));
        this.openedDocuments = this.openedDocuments.filter(tab => inDock.has(tab));
        if (this.lastTerminal !== undefined && !inDock.has(this.lastTerminal))
            this.lastTerminal = undefined;
        for (const [placementKey, tabBar] of this.documentAreas) {
            if (!this.tabBarIsShown(tabBar))
                this.documentAreas.delete(placementKey);
        }
        this.restoredDocumentAreas = this.restoredDocumentAreas.filter(tabBar => this.tabBarIsShown(tabBar));
    }

    /**
     * The tab area a split of the placement @p placementKey made while it holds tabs. A placement without one takes a
     * tab area of documents restored from a snapshot.
     */
    private documentAreaOf(placementKey: string): TabBar<Widget> | undefined {
        const known = this.documentAreas.get(placementKey);
        if (known !== undefined && this.tabBarIsShown(known))
            return known;
        this.documentAreas.delete(placementKey);
        const restored = this.restoredDocumentAreas.find(tabBar =>
            this.tabBarIsShown(tabBar) && this.holdsOnlyDocuments(tabBar));
        if (restored === undefined)
            return undefined;
        this.restoredDocumentAreas = this.restoredDocumentAreas.filter(tabBar => tabBar !== restored);
        this.documentAreas.set(placementKey, restored);
        return restored;
    }

    private holdsOnlyDocuments(tabBar: TabBar<Widget>): boolean {
        return tabBar.titles.length > 0 && tabBar.titles.every(title => title.owner instanceof DocumentTab);
    }

    private addAfterLastTab(tab: Widget, tabBar: TabBar<Widget>) {
        this.dock.addWidget(tab, { mode: 'tab-after', ref: tabBar.titles[tabBar.titles.length - 1].owner });
    }

    /** The widget while the dock shows it, undefined once it left the dock. */
    private shown<WidgetType extends Widget>(widget: WidgetType | undefined): WidgetType | undefined {
        const inDock = widget !== undefined && this.findWidget(candidate => candidate === widget) !== undefined;
        return inDock ? widget : undefined;
    }

    private anchorWidget(anchor: DocumentAnchor): Widget | undefined {
        if (anchor === 'Terminal') {
            return this.shown(this.lastTerminal) ??
                this.findWidget(widget => widget instanceof Terminal || widget instanceof LocalShellTerminal);
        }
        const type = anchorTypes[anchor];
        return type === undefined ? undefined : this.findWidget(widget => widget instanceof type);
    }

    private tabBarIsShown(tabBar: TabBar<Widget>): boolean {
        return tabBar.titles.length > 0 && Array.from(this.dock.tabBars()).includes(tabBar);
    }

    private tabBarOf(widget: Widget): TabBar<Widget> | undefined {
        return Array.from(this.dock.tabBars()).find(bar => bar.titles.includes(widget.title));
    }

    /** The widget whose view or tab holds node, undefined for any other node. */
    private widgetAt(node: Node): Widget | undefined {
        const tabBar = this.tabAreaOf(node);
        if (tabBar === undefined)
            return undefined;
        const tabs = Array.from(tabBar.contentNode.children);
        const tabIndex = tabs.findIndex(tabNode => tabNode.contains(node));
        if (tabIndex >= 0)
            return tabBar.titles[tabIndex]?.owner;
        return tabBar.titles.find(title => title.owner.node.contains(node))?.owner;
    }

    private makeDocumentTab(documentId: string): DocumentTab | undefined {
        const view = this.factories.documentFactory(documentId);
        if (!view) {
            console.warn(`Dropping the tab of document ${documentId}, it has no view`);
            return undefined;
        }
        const tab = new DocumentTab(
            documentId,
            () => view.node,
            this.factories.documentDelete,
            this.factories.documentCloseRequest
        );
        tab.setDocumentTitle(view.title);
        return tab;
    }

    private findDocumentTab(documentId: string): DocumentTab | undefined {
        return this.findWidget(widget => widget instanceof DocumentTab && widget.documentId === documentId) as
            DocumentTab | undefined;
    }

    private findWidget(predicate: (widget: Widget) => boolean): Widget | undefined {
        for (const widget of this.dock.widgets()) {
            if (predicate(widget))
                return widget;
        }
        return undefined;
    }

    private makeFileTracking(): FileTracking {
        const fileTracking = new FileTracking(
            'File Tracking',
            this.factories.fileTrackingFactory,
            this.factories.fileTrackingDelete,
            this.factories.fileTrackingActivated
        );
        if (this.fileTrackingAttention !== undefined)
            fileTracking.applyAttention({ ...this.fileTrackingAttention, pulse: false });
        return fileTracking;
    }

    private applyDefaultSplit(dock: DockPanel) {
        const saved = dock.saveLayout();
        const main = saved.main as DockLayout.ISplitAreaConfig;
        if (main) {
            const children = main.children;
            if (children) {
                const first = children[0] as DockLayout.ISplitAreaConfig;
                if (first) {
                    first.sizes = [0.5, 0.5];
                }
            }
            main.sizes = [0.42, 0.58];
        }
        dock.restoreLayout(saved);
    }
}