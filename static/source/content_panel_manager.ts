import { ContentPanel, LayoutPurpose, PanelFactories } from './content_panel';
import { DocumentTitle } from './content_panels/document_tab';
import {
    DockPanel,
    Widget,
    TabBar
} from '@lumino/widgets';
import { ChannelId } from './ids.ts';
import { PanelTitleKey, panelTitles } from './content_panels/panel_titles';
import { FileTrackingAttention } from './content_panels/file_tracking';

interface addPanelArguments {
    host: HTMLElement;
    id: string;
    engineType: string;
    layoutString: string;
    terminalFactory: () => HTMLElement;
    terminalDelete: (channelId: ChannelId | undefined) => any;
    localShellFactory: (shellName: string) => HTMLElement;
    localShellDelete: (channelId: ChannelId | undefined) => any;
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

    addDocumentTab = (panelId: string, documentId: string): boolean =>
        this.panels.get(panelId)?.addDocumentTab(documentId) ?? false;

    closeDocumentTab = (panelId: string, documentId: string): boolean =>
        this.panels.get(panelId)?.closeDocumentTab(documentId) ?? false;

    activateDocumentTab = (panelId: string, documentId: string): boolean =>
        this.panels.get(panelId)?.activateDocumentTab(documentId) ?? false;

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