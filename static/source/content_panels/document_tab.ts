import { Message } from '@lumino/messaging';
import { NuiWidget } from './nui_widget';

const documentLayoutPrefix = 'document:';

/** What the tab of a document shows, set by C++. */
interface DocumentTitle {
    label: string;
    caption: string;
    dirty: boolean;
}

/**
 * The tab of a document. Its view comes from C++, which also decides about closing it: a close request goes to C++,
 * which closes the tab through ContentPanel.closeDocumentTab once the document may go.
 */
class DocumentTab extends NuiWidget {
    readonly documentId: string;
    private readonly onCloseRequested: (documentId: string) => any;
    private readonly onUsed: (tab: DocumentTab) => void;

    constructor(
        documentId: string,
        factory: () => HTMLElement,
        deleter: (documentId: string) => any,
        onCloseRequested: (documentId: string) => any,
        onUsed: (tab: DocumentTab) => void
    ) {
        super(documentId, factory, () => deleter(documentId), documentLayoutId(documentId));
        this.documentId = documentId;
        this.onCloseRequested = onCloseRequested;
        this.onUsed = onUsed;
        this.title.closable = true;
        this.node.addEventListener('focusin', () => this.onUsed(this));
    }

    setDocumentTitle(title: DocumentTitle) {
        this.title.label = title.label;
        this.title.caption = title.caption;
        const dataset: Record<string, string> = {};
        if (title.dirty)
            dataset.dirty = '';
        this.title.dataset = dataset;
    }

    /** Closes the tab for good, without asking C++ again. */
    closeNow() {
        this.dispose();
    }

    protected onCloseRequest(_msg: Message): void {
        this.onCloseRequested(this.documentId);
    }

    protected onActivateRequest(msg: Message): void {
        super.onActivateRequest(msg);
        this.onUsed(this);
    }
}

function documentLayoutId(documentId: string): string {
    return documentLayoutPrefix + documentId;
}

/** The document id of a layout id, undefined for other widgets. */
function documentIdOfLayoutId(layoutId: string): string | undefined {
    if (!layoutId.startsWith(documentLayoutPrefix))
        return undefined;
    return layoutId.slice(documentLayoutPrefix.length);
}

export { DocumentTab, DocumentTitle, documentIdOfLayoutId };
