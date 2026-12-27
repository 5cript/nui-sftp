import * as monaco from "monaco-editor/esm/vs/editor/editor.api.js";
// Editor features (find, folding, formatting, context menu, ...), editor.api alone has none.
import "monaco-editor/esm/vs/features/register.all.js";
import "monaco-editor/esm/vs/languages/features/json/register.js";
// Tokenizers of the other languages, each loaded on first use.
import "monaco-editor/esm/vs/languages/definitions/register.all.js";

const themeName = "nui-sftp";

// Monaco's prebuilt, self-contained workers, copied next to the bundle by
// _cmake/copy_monaco_workers.cmake. Parcel's own bundling of the worker entries breaks them.
(globalThis as any).MonacoEnvironment = {
    getWorker(_workerId: string, label: string) {
        const worker = label === "json" ? "json" : "editor";
        return new Worker(new URL(`monaco/${worker}.worker.js`, document.baseURI), { name: label });
    },
};

/**
 * Resolves a CSS color expression (var(), color-mix(), oklch(), ...) to #rrggbbaa.
 */
const resolveColor = (() => {
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = 1;
    const context = canvas.getContext("2d", { willReadFrequently: true })!;

    return (expression: string, fallback: string): string => {
        const probe = document.createElement("span");
        probe.style.display = "none";
        probe.style.color = fallback;
        probe.style.color = expression;
        document.body.appendChild(probe);
        const computed = getComputedStyle(probe).color;
        probe.remove();

        context.clearRect(0, 0, 1, 1);
        context.fillStyle = fallback;
        context.fillStyle = computed;
        context.fillRect(0, 0, 1, 1);
        const [red, green, blue, alpha] = context.getImageData(0, 0, 1, 1).data;
        return "#" + [red, green, blue, alpha].map((channel) => channel.toString(16).padStart(2, "0")).join("");
    };
})();

const withAlpha = (color: string, alpha: number): string => {
    return color.substring(0, 7) + Math.round(alpha * 255).toString(16).padStart(2, "0");
};

const applyTheme = () => {
    const isLight = document.documentElement.dataset.theme === "light";
    const background = resolveColor("var(--background-color-fields)", isLight ? "#ffffff" : "#1e1e1e");
    const foreground = resolveColor("var(--color-fields)", isLight ? "#000000" : "#d4d4d4");
    const accent = resolveColor("var(--theme-color)", "#90d26d");
    const subdued = resolveColor("var(--subdued-text)", "#888888");
    const border = resolveColor("var(--border-color-fields)", "#505050");

    monaco.editor.defineTheme(themeName, {
        base: isLight ? "vs" : "vs-dark",
        inherit: true,
        rules: [],
        colors: {
            "editor.background": background,
            "editor.foreground": foreground,
            "editorGutter.background": background,
            "editorLineNumber.foreground": subdued,
            "editorLineNumber.activeForeground": foreground,
            "editorCursor.foreground": accent,
            "editor.selectionBackground": withAlpha(accent, 0.3),
            "editor.inactiveSelectionBackground": withAlpha(accent, 0.15),
            "editor.lineHighlightBorder": withAlpha(border, 0.5),
            "focusBorder": accent,
        },
    });
    monaco.editor.setTheme(themeName);
};

let themeRefreshScheduled = false;
const scheduleThemeRefresh = () => {
    if (themeRefreshScheduled)
        return;
    themeRefreshScheduled = true;
    requestAnimationFrame(() => {
        themeRefreshScheduled = false;
        applyTheme();
    });
};

new MutationObserver(scheduleThemeRefresh).observe(document.documentElement, {
    attributes: true,
    attributeFilter: ["data-theme", "data-custom-theme"],
});

// A custom theme stylesheet applies its variables only once it loaded.
new MutationObserver((mutations) => {
    for (const mutation of mutations) {
        for (const node of mutation.addedNodes) {
            if (node instanceof HTMLLinkElement && node.rel === "stylesheet")
                node.addEventListener("load", scheduleThemeRefresh, { once: true });
        }
    }
}).observe(document.head, { childList: true });

let themeApplied = false;

const ensureTheme = () => {
    if (themeApplied)
        return;
    applyTheme();
    themeApplied = true;
};

/**
 * The editor settings of the app, see Documents::monacoSettingsOf. tabSize and insertSpaces are global in Monaco: every
 * model takes them, where it does not detect its own indentation.
 */
interface EditorSettings {
    fontFamily: string;
    fontSize: number;
    tabSize: number;
    insertSpaces: boolean;
    wordWrap: "on" | "off";
    renderWhitespace: "none" | "boundary" | "selection" | "trailing" | "all";
}

const editorOptions = (readOnly: boolean): monaco.editor.IStandaloneEditorConstructionOptions => ({
    readOnly,
    theme: themeName,
    automaticLayout: true,
    minimap: { enabled: false },
    scrollBeyondLastLine: false,
    // Overflow widgets on <body> would sit below a modal <dialog> in the top layer.
    fixedOverflowWidgets: false,
    formatOnPaste: true,
    // The default prompt offers to delete U+2028 and U+2029, which would change the bytes of a Text file.
    unusualLineTerminators: "off",
});

/** The cursor and the scroll position a model had in its last editor. */
const viewStates = new WeakMap<monaco.editor.ITextModel, monaco.editor.ICodeEditorViewState | null>();

(globalThis as any).codeEditor = {
    /**
     * Creates an editor inside host, with a model of its own.
     */
    create(host: HTMLElement, options: { value?: string; language?: string; readOnly?: boolean }) {
        ensureTheme();
        return monaco.editor.create(host, {
            ...editorOptions(options.readOnly ?? false),
            value: options.value ?? "",
            language: options.language ?? "plaintext",
        });
    },

    /**
     * Creates a model that outlives the editors showing it, with "\n" or "\r\n" for new lines.
     */
    createModel(value: string, language: string, endOfLine: string) {
        const model = monaco.editor.createModel(value, language);
        model.setEOL(endOfLine === "\r\n" ? monaco.editor.EndOfLineSequence.CRLF : monaco.editor.EndOfLineSequence.LF);
        return model;
    },

    /**
     * Replaces the text of model and its line ending for new lines. Clears the undo history: the old text is gone.
     */
    replaceText(model: monaco.editor.ITextModel, value: string, endOfLine: string) {
        model.setValue(value);
        model.setEOL(endOfLine === "\r\n" ? monaco.editor.EndOfLineSequence.CRLF : monaco.editor.EndOfLineSequence.LF);
    },

    /**
     * Switches the line ending of model as one step of its undo history, so an undo brings the old one back.
     */
    pushEndOfLine(model: monaco.editor.ITextModel, endOfLine: string) {
        model.pushStackElement();
        model.pushEOL(endOfLine === "\r\n" ? monaco.editor.EndOfLineSequence.CRLF : monaco.editor.EndOfLineSequence.LF);
        model.pushStackElement();
    },

    /**
     * Calls callback with the operations of each edit before model applies them: its change event merges a thousand
     * or more into one change. Every edit but undo, redo, setValue and setEOL goes through applyEdits, also
     * pushEditOperations. An edit that changes nothing (only no-ops) or throws gets no change event: callback then
     * gets null after it, so that its operations never go to the next edit's event.
     */
    onEditOperations(model: monaco.editor.ITextModel, callback: (operations: monaco.editor.IIdentifiedSingleEditOperation[] | null) => void): monaco.IDisposable {
        const applyEdits = model.applyEdits;
        (model as any).applyEdits = function (this: monaco.editor.ITextModel, operations: monaco.editor.IIdentifiedSingleEditOperation[], ...rest: unknown[]) {
            const versionBefore = this.getVersionId();
            callback(operations);
            try {
                return (applyEdits as any).call(this, operations, ...rest);
            } finally {
                if (this.getVersionId() === versionBefore)
                    callback(null);
            }
        };
        return { dispose() { delete (model as any).applyEdits; } };
    },

    /**
     * Calls callback whenever editor shows other lines or columns: with true when it only scrolled, with false when
     * what it shows may differ at the same scroll position (its size, folds, font or model changed).
     */
    onShownLinesChange(editor: monaco.editor.IStandaloneCodeEditor, callback: (scrolled: boolean) => void): monaco.IDisposable {
        const subscriptions = [
            editor.onDidScrollChange((event) => {
                if (event.scrollTopChanged || event.scrollLeftChanged)
                    callback(true);
            }),
            editor.onDidLayoutChange(() => callback(false)),
            editor.onDidChangeHiddenAreas(() => callback(false)),
            editor.onDidChangeConfiguration(() => callback(false)),
            editor.onDidChangeModel(() => callback(false)),
        ];
        return { dispose() { subscriptions.forEach((subscription) => subscription.dispose()); } };
    },

    /**
     * What decides which columns of editor are on screen: the horizontal scroll position and the text area's width in
     * pixels, the width of a typical character, and how many columns of a line it draws at most (-1 for all).
     */
    viewMetrics(editor: monaco.editor.IStandaloneCodeEditor) {
        return {
            scrollLeft: editor.getScrollLeft(),
            width: editor.getLayoutInfo().contentWidth,
            characterWidth: editor.getOption(monaco.editor.EditorOption.fontInfo).typicalHalfwidthCharacterWidth,
            renderedColumns: editor.getOption(monaco.editor.EditorOption.stopRenderingLineAfter),
        };
    },

    /**
     * Sets the Raw text markers of editor in collection: a label after the end of each line in endings, a box with
     * the byte in place of each escape in escapes.
     */
    setRawTextMarkers(
        editor: monaco.editor.IStandaloneCodeEditor,
        collection: monaco.editor.IEditorDecorationsCollection,
        endings: { line: number; label: string; className: string; hover: string }[],
        escapes: { line: number; column: number; label: string; hover: string }[],
    ) {
        const model = editor.getModel();
        if (!model)
            return collection.clear();
        const none = monaco.editor.InjectedTextCursorStops.None;
        const decorations: monaco.editor.IModelDeltaDecoration[] = [];
        for (const ending of endings) {
            const column = model.getLineMaxColumn(ending.line);
            decorations.push({
                range: new monaco.Range(ending.line, column, ending.line, column),
                options: {
                    showIfCollapsed: true,
                    hoverMessage: { value: ending.hover },
                    after: { content: ending.label, inlineClassName: ending.className, cursorStops: none },
                },
            });
        }
        for (const escape of escapes) {
            decorations.push({
                range: new monaco.Range(escape.line, escape.column, escape.line, escape.column + 1),
                options: {
                    inlineClassName: "raw-text-escape",
                    inlineClassNameAffectsLetterSpacing: true,
                    hoverMessage: { value: escape.hover },
                    before: { content: escape.label, inlineClassName: "raw-text-escape-label", cursorStops: none },
                },
            });
        }
        collection.set(decorations);
    },

    /**
     * Calls callback with the line and the column of the cursor whenever it moves.
     */
    onCursorChange(editor: monaco.editor.IStandaloneCodeEditor, callback: (line: number, column: number) => void): monaco.IDisposable {
        return editor.onDidChangeCursorPosition((event) => callback(event.position.lineNumber, event.position.column));
    },

    /**
     * Opens Monaco's find widget, as Ctrl+F does.
     */
    find(editor: monaco.editor.IStandaloneCodeEditor) {
        editor.focus();
        editor.getAction("actions.find")?.run();
    },

    /**
     * Calls callback whenever the find widget opens or closes.
     */
    onFindChange(editor: monaco.editor.IStandaloneCodeEditor, callback: (open: boolean) => void): monaco.IDisposable {
        const state = (editor.getContribution("editor.contrib.findController") as any)?.getState();
        if (!state)
            return { dispose() {} };
        return state.onFindReplaceStateChange((event: { isRevealed: boolean }) => {
            if (event.isRevealed)
                callback(state.isRevealed);
        });
    },

    /**
     * Creates an editor inside host that shows model, with the cursor and the scroll position of its last editor.
     */
    attach(host: HTMLElement, model: monaco.editor.ITextModel, options: { readOnly?: boolean; settings?: EditorSettings }) {
        ensureTheme();
        const editor = monaco.editor.create(host, { ...editorOptions(options.readOnly ?? false), ...options.settings, model });
        editor.restoreViewState(viewStates.get(model) ?? null);
        return editor;
    },

    /**
     * Applies changed editor settings to editor.
     */
    applySettings(editor: monaco.editor.IStandaloneCodeEditor, settings: EditorSettings) {
        editor.updateOptions(settings);
    },

    /**
     * Runs callback on Ctrl+S (Cmd+S on macOS) in this editor alone, instead of the browser's save. addCommand would
     * bind the key for every editor. Dispose the returned action before the editor: the editor does not own it.
     */
    onSaveKey(editor: monaco.editor.IStandaloneCodeEditor, callback: () => void): monaco.IDisposable {
        return editor.addAction({
            id: "nui-sftp.save",
            label: "Save",
            keybindings: [monaco.KeyMod.CtrlCmd | monaco.KeyCode.KeyS],
            run: () => callback(),
        });
    },

    /** Runs callback on Ctrl+Shift+S (Cmd+Shift+S on macOS) in this editor alone, like onSaveKey. */
    onSaveAsKey(editor: monaco.editor.IStandaloneCodeEditor, callback: () => void): monaco.IDisposable {
        return editor.addAction({
            id: "nui-sftp.save-as",
            label: "Save As",
            keybindings: [monaco.KeyMod.CtrlCmd | monaco.KeyMod.Shift | monaco.KeyCode.KeyS],
            run: () => callback(),
        });
    },

    getLanguages() {
        return monaco.languages.getLanguages();
    },

    setModelLanguage(model: monaco.editor.ITextModel, language: string) {
        monaco.editor.setModelLanguage(model, language);
    },

    setLanguage(editor: monaco.editor.IStandaloneCodeEditor, language: string) {
        const model = editor.getModel();
        if (model)
            monaco.editor.setModelLanguage(model, language);
    },

    /**
     * Disposes the editor; its model stays.
     */
    dispose(editor: monaco.editor.IStandaloneCodeEditor) {
        const model = editor.getModel();
        if (model)
            viewStates.set(model, editor.saveViewState());
        editor.dispose();
    },

    applyTheme,
};
