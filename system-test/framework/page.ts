// The page of an application seen from a test: run code in it, wait for it, click like a user. The parts of the
// application (settings, sessions, ...) are built on this, a test only needs it for what they do not cover yet.
import fs from "node:fs";
import path from "node:path";
import {DevToolsConnection} from "./devtools_connection.ts";
import type {ConnectOptions} from "./devtools_connection.ts";
import {mentionPattern} from "./expectations.ts";
import {TimeoutError, withTimeout} from "./utility.ts";

/** How long waits and clicks wait unless told otherwise. */
export const defaultPageTimeoutMilliseconds = 5_000;
/** The test build of the frontend names its elements with this attribute, see frontend/test_injections.hpp. */
export const testAttributePrefix = "data-test-";
const testIdAttribute = `${testAttributePrefix}id`;
const rendererCrash = "the renderer process of the page crashed";
/** The buttons of a mouse a test clicks with, and their bit in the buttons that are held. */
const mouseButtonBits = {left: 1, right: 2} as const;
export type MouseButton = keyof typeof mouseButtonBits;
/** How far the mouse moves with the button held to start a drag: more than a click may wobble. */
const dragStartDistance = 10;

/** The bits of the modifiers of a key press. */
const modifierBits: Record<string, number> = {Alt: 1, Control: 2, Meta: 4, Shift: 8};
/** The keys a test presses that are no character: their code and their Windows virtual key code. */
const namedKeys: Record<string, {code: string; keyCode: number; key?: string}> = {
    Backspace: {code: "Backspace", keyCode: 8},
    Tab: {code: "Tab", keyCode: 9},
    Enter: {code: "Enter", keyCode: 13},
    Escape: {code: "Escape", keyCode: 27},
    Space: {code: "Space", keyCode: 32, key: " "},
    End: {code: "End", keyCode: 35},
    Home: {code: "Home", keyCode: 36},
    PageUp: {code: "PageUp", keyCode: 33},
    PageDown: {code: "PageDown", keyCode: 34},
    ArrowLeft: {code: "ArrowLeft", keyCode: 37},
    ArrowUp: {code: "ArrowUp", keyCode: 38},
    ArrowRight: {code: "ArrowRight", keyCode: 39},
    ArrowDown: {code: "ArrowDown", keyCode: 40},
    Delete: {code: "Delete", keyCode: 46},
    F1: {code: "F1", keyCode: 112},
    F2: {code: "F2", keyCode: 113},
    F3: {code: "F3", keyCode: 114},
    F5: {code: "F5", keyCode: 116},
    ContextMenu: {code: "ContextMenu", keyCode: 93},
};

/** The bits of the modifiers held, by their names: ["Control", "Shift"]. */
function modifierBitsOf(held: string[]): number {
    return held.reduce((bits, modifier) => {
        if (modifierBits[modifier] === undefined)
            throw new Error(`no such modifier: ${modifier}`);
        return bits | modifierBits[modifier];
    }, 0);
}

/** The event of a key press like "Control+S", without its type. */
function keyEventOf(chord: string): {key: string; code: string; windowsVirtualKeyCode: number; modifiers: number} {
    const parts = chord.split("+");
    const key = parts.pop()!;
    const modifiers = modifierBitsOf(parts);
    const named = namedKeys[key];
    if (named === undefined && !/^[A-Za-z]$/.test(key))
        throw new Error(`no such key: ${key}`);
    const {code, keyCode} = named ?? {code: `Key${key.toUpperCase()}`, keyCode: key.toUpperCase().charCodeAt(0)};
    return {key: named?.key ?? key, code, windowsVirtualKeyCode: keyCode, modifiers};
}

const toolkitSource = fs.readFileSync(path.join(import.meta.dirname, "page_toolkit.js"), "utf8");

/** The page threw while it ran code of a test. */
export class PageError extends Error {
    constructor(message: string) {
        super(message);
        this.name = "PageError";
    }
}

export interface WaitOptions {
    timeoutMilliseconds?: number;
}

export interface MentionOptions extends WaitOptions {
    /** Parts the text must not mention. */
    without?: string[];
}

/** Calls of a backend function the page holds back, see Page.holdBackendCalls(). */
export interface HeldBackendCalls {
    /** Waits until the page made at least that many calls. */
    waitForHeld(count: number, options?: WaitOptions): Promise<void>;
    /** The arguments of the calls held so far, as JSON: callbacks are left out. */
    heldArguments(): Promise<unknown[][]>;
    /** Lets the calls held so far and every later one through. */
    release(): Promise<void>;
    /**
     * Answers the held call of that index, counted from 0, without the backend: calls the page's function its first
     * argument names, itself or as callbackId, as the backend's answer would. For calls like RpcFilesystem::listFiles
     * and Nui::showSaveDialog.
     */
    answer(index: number, value: unknown): Promise<void>;
}

/** A rectangle of the viewport in pixels. */
export interface Box {
    x: number;
    y: number;
    width: number;
    height: number;
}

/** Calls the page holds back by the end of their name, see Page.holdFutureBackendCalls(). */
export interface HeldFutureCalls {
    /** Waits until the page made at least that many calls. */
    waitForHeld(count: number, options?: WaitOptions): Promise<void>;
    /** How many calls are held right now. */
    heldCount(): Promise<number>;
    /** Answers the oldest held call in place of the backend, which never gets it. */
    answerFirst(value: unknown): Promise<void>;
    /** Lets the calls held so far and every later one through. */
    release(): Promise<void>;
}

/** How the toolkit in the page finds elements. */
interface ElementSpec {
    css: string;
    /** Only elements whose trimmed text is exactly this. */
    text?: string;
    /** Only the match of this index, counted from 0. */
    index?: number;
    within?: ElementSpec;
}

/** The CSS selector of the elements whose attribute has exactly that value, whatever characters the value has. */
export function byAttribute(name: string, value: string): string {
    // As code points: CSS reads the escapes of JSON differently, a line break for one.
    const escaped = value.replace(/["\\\u0000-\u001f\u007f]/g, (character) => `\\${character.codePointAt(0)!.toString(16)} `);
    return `[${name}="${escaped}"]`;
}

/** The CSS selector of the element with a test id, optionally with more test attributes: {name: "local"}. */
export function byTestId(id: string, attributes: Record<string, string> = {}): string {
    const more = Object.entries(attributes).map(([name, value]) => byAttribute(`${testAttributePrefix}${name}`, value));
    return `${byAttribute(testIdAttribute, id)}${more.join("")}`;
}

function describe(spec: ElementSpec): string {
    const text = spec.text === undefined ? "" : ` with the text "${spec.text}"`;
    const index = spec.index === undefined ? "" : ` (match ${spec.index})`;
    const within = spec.within === undefined ? "" : ` inside ${describe(spec.within)}`;
    return `${spec.css}${text}${index}${within}`;
}

export class Page {
    private readonly connection: DevToolsConnection;
    private readonly thrown: string[] = [];
    private rendererCrashed = false;

    /** Connects to the page of an application and installs the toolkit into it. */
    static async connect(options: ConnectOptions): Promise<Page> {
        const page = new Page(await DevToolsConnection.connect(options));
        await page.connection.send("Runtime.enable");
        await page.connection.send("Page.enable");
        await page.connection.send("Page.addScriptToEvaluateOnNewDocument", {source: toolkitSource});
        await page.evaluate(toolkitSource);
        return page;
    }

    private constructor(connection: DevToolsConnection) {
        this.connection = connection;
        connection.on("Runtime.exceptionThrown", ({exceptionDetails}) => {
            this.thrown.push(exceptionDetails.exception?.description ?? exceptionDetails.text ?? "the page threw");
        });
        // A page without its process answers nothing, so whatever waits for it fails now instead of at its timeout.
        connection.on("Inspector.targetCrashed", () => {
            this.rendererCrashed = true;
            connection.abandon(new PageError(rendererCrash));
        });
    }

    /**
     * What the page threw and nothing caught since the test connected to it, oldest first. The frontend throws
     * nothing while it works: an entry here means that a part of it broke, a crash of its WebAssembly code included.
     */
    get uncaughtErrors(): readonly string[] {
        return this.thrown;
    }

    /** Whether the renderer process of the page crashed. Nothing can be done with the page after that. */
    get crashed(): boolean {
        return this.rendererCrashed;
    }

    /** Whether the connection to the page closed, as it does when the application exits. */
    get disconnected(): boolean {
        return this.connection.closed;
    }

    close(): void {
        this.connection.close();
    }

    /**
     * Asks the window to close through CDP Page.close, which asks the application first, after the page's beforeunload
     * and pagehide. Resolves once the request was made, not when the window closed.
     */
    async requestClose(): Promise<void> {
        await this.connection.send("Page.close");
    }

    /**
     * Runs JavaScript in the page and resolves its JSON-able result, promises are awaited.
     *
     *   const title = await page.evaluate<string>("document.title");
     */
    async evaluate<Result = unknown>(expression: string): Promise<Result> {
        const reply = await this.connection.send("Runtime.evaluate", {
            expression,
            awaitPromise: true,
            returnByValue: true,
            userGesture: true,
        });
        if (reply.exceptionDetails !== undefined) {
            const details = reply.exceptionDetails;
            throw new PageError(details.exception?.description ?? details.text ?? "the page threw");
        }
        return reply.result?.value as Result;
    }

    /**
     * Waits inside the page until the expression is truthy and resolves its value. The page checks again after every
     * DOM change. An expression that throws counts as "not yet".
     *
     * @param what Names what is waited for in the error of a timeout.
     */
    async waitFor<Result = unknown>(expression: string, what: string, options: WaitOptions = {}): Promise<Result> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const result = await this.evaluate<{ok: boolean; value: Result; error: string | null}>(
            `__systemTest.waitFor(() => (${expression}), ${timeout})`,
        );
        if (result.ok)
            return result.value;
        const lastError = result.error === null ? "" : `, the last check threw: ${result.error}`;
        throw new TimeoutError(`waited ${timeout} ms for ${what}${lastError}${await this.openDialogsNote()}`);
    }

    /** An element by CSS selector. Nothing is looked up before something is done with it. */
    element(css: string, text?: string): PageElement {
        return new PageElement(this, {css, text});
    }

    /** An element by its test id, optionally with more test attributes: {name: "local"}. */
    byTestId(id: string, attributes: Record<string, string> = {}): PageElement {
        return this.element(byTestId(id, attributes));
    }

    /** A click with the real mouse at a place of the viewport, with modifiers held: ["Shift"]. */
    async clickAt(x: number, y: number, button: MouseButton = "left", held: string[] = []): Promise<void> {
        const modifiers = modifierBitsOf(held);
        const mouse = (type: string, buttons: number): Promise<unknown> =>
            this.connection.send("Input.dispatchMouseEvent", {type, x, y, button, buttons, clickCount: 1, modifiers});
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y});
        // Sent together: a wait for the answer to the press would give the page time to change below the held button.
        await Promise.all([mouse("mousePressed", mouseButtonBits[button]), mouse("mouseReleased", 0)]);
    }

    /** A double click with the real mouse at a place of the viewport. */
    async doubleClickAt(x: number, y: number): Promise<void> {
        const mouse = (type: string, buttons: number, clickCount: number): Promise<unknown> =>
            this.connection.send("Input.dispatchMouseEvent", {type, x, y, button: "left", buttons, clickCount});
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y});
        await Promise.all([1, 2].flatMap((clickCount) => [
            mouse("mousePressed", mouseButtonBits.left, clickCount),
            mouse("mouseReleased", 0, clickCount),
        ]));
    }

    /** Moves the real mouse to a place of the viewport, without a click. */
    async moveMouseTo(x: number, y: number): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y});
    }

    /** Gives the page another size, as a resize of the window does. */
    async resize(width: number, height: number): Promise<void> {
        await this.connection.send("Emulation.setDeviceMetricsOverride", {width, height, deviceScaleFactor: 1, mobile: false});
        await this.nextFrames();
    }

    /** Turns the real mouse wheel at a place of the viewport, down for a positive number of pixels. */
    async turnWheelAt(x: number, y: number, pixels: number): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseWheel", x, y, deltaX: 0, deltaY: pixels});
    }

    /** Drags with the left mouse button from one place of the viewport to another, in steps. */
    async drag(fromX: number, fromY: number, toX: number, toY: number, steps = 10): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x: fromX, y: fromY});
        await this.connection.send("Input.dispatchMouseEvent", {type: "mousePressed", x: fromX, y: fromY, button: "left", buttons: 1, clickCount: 1});
        for (let step = 1; step <= steps; ++step) {
            const x = fromX + ((toX - fromX) * step) / steps;
            const y = fromY + ((toY - fromY) * step) / steps;
            await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y, button: "left", buttons: 1});
        }
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseReleased", x: toX, y: toY, button: "left", buttons: 0, clickCount: 1});
    }

    /** Presses the left mouse button at a place of the viewport and holds it, until mouseUpAt. */
    async mouseDownAt(x: number, y: number): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y});
        await this.connection.send("Input.dispatchMouseEvent", {type: "mousePressed", x, y, button: "left", buttons: 1, clickCount: 1});
    }

    /** Moves the real mouse with the left button held. */
    async moveHeldMouseTo(x: number, y: number): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseMoved", x, y, button: "left", buttons: 1});
    }

    /** Releases the left mouse button held since mouseDownAt. */
    async mouseUpAt(x: number, y: number): Promise<void> {
        await this.connection.send("Input.dispatchMouseEvent", {type: "mouseReleased", x, y, button: "left", buttons: 0, clickCount: 1});
    }

    /**
     * Sends one mouse event at a place of the viewport with these buttons held after it: a press or release of
     * button, or a move. For chords: press the right button while the left one is held.
     */
    async mouseEventAt(type: "mousePressed" | "mouseReleased" | "mouseMoved", x: number, y: number, button: MouseButton | "none", held: MouseButton[]): Promise<void> {
        const buttons = held.reduce((bits, name) => bits | mouseButtonBits[name], 0);
        await this.connection.send("Input.dispatchMouseEvent", {type, x, y, button, buttons, clickCount: type === "mouseMoved" ? 0 : 1});
    }

    /**
     * Presses the left mouse button at a place of the viewport and moves the mouse until the browser starts a drag,
     * which it then leaves to the test: to go on with sendDragEvent and to end with endDrag. Resolves its data.
     */
    async beginDrag(x: number, y: number, timeoutMilliseconds: number): Promise<object> {
        await this.connection.send("Input.setInterceptDrags", {enabled: true});
        let stopListening = (): void => {};
        const started = new Promise<object>((resolve) => {
            stopListening = this.connection.on("Input.dragIntercepted", ({data}) => resolve(data));
        });
        try {
            await this.mouseDownAt(x, y);
            await this.moveHeldMouseTo(x + dragStartDistance, y + dragStartDistance);
            return await withTimeout(started, timeoutMilliseconds, `the start of a drag at ${x}, ${y}`);
        } catch (error) {
            await this.endDrag(x, y);
            throw error;
        } finally {
            stopListening();
        }
    }

    /** Sends an event of a drag that beginDrag started, with modifiers held: ["Control"]. */
    async sendDragEvent(type: "dragEnter" | "dragOver" | "drop", x: number, y: number, data: object, held: string[] = []): Promise<void> {
        await this.connection.send("Input.dispatchDragEvent", {type, x, y, data, modifiers: modifierBitsOf(held)});
    }

    /** Releases the mouse button of a drag that beginDrag started. */
    async endDrag(x: number, y: number): Promise<void> {
        await this.mouseUpAt(x, y);
        await this.connection.send("Input.setInterceptDrags", {enabled: false});
    }

    /** Resolves after two frames of the page: what a frame started has been drawn. */
    async nextFrames(): Promise<void> {
        await this.evaluate("new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)))");
    }

    /** The text in the clipboard. */
    async clipboardText(): Promise<string> {
        // The grant replaces all others, writing stays allowed.
        await this.connection.send("Browser.grantPermissions", {permissions: ["clipboardReadWrite", "clipboardSanitizedWrite"]});
        return this.evaluate<string>("navigator.clipboard.readText()");
    }

    /** Puts text where the focus is, the way an input method inserts it: no key events. */
    async insertText(text: string): Promise<void> {
        await this.connection.send("Input.insertText", {text});
    }

    /** Types text on the real keyboard where the focus is, with the key events of each character. */
    async type(text: string): Promise<void> {
        for (const character of text) {
            await this.connection.send("Input.dispatchKeyEvent", {type: "keyDown", key: character, text: character});
            await this.connection.send("Input.dispatchKeyEvent", {type: "keyUp", key: character});
        }
    }

    /**
     * Presses and releases a key on the real keyboard, with modifiers held: "Control+S", "Control+End", "Enter". A
     * key is a letter or one of Backspace, Tab, Enter, Escape, Space, End, Home, PageUp, PageDown, Delete, the
     * arrows, F1, F2, F3, F5 and ContextMenu. Enter sends no character, so it does not press a focused button: Space does.
     */
    async press(chord: string): Promise<void> {
        const event = keyEventOf(chord);
        await this.connection.send("Input.dispatchKeyEvent", {...event, type: "rawKeyDown"});
        await this.connection.send("Input.dispatchKeyEvent", {...event, type: "keyUp"});
    }

    /** Holds a key of press() until `until` resolved: it goes down, repeats once then and comes up. Enter sends its character. */
    async hold(chord: string, until: () => Promise<void>): Promise<void> {
        const event = keyEventOf(chord);
        const down = {...event, type: "keyDown", ...(event.key === "Enter" ? {text: "\r"} : {})};
        await this.connection.send("Input.dispatchKeyEvent", down);
        try {
            await until();
            await this.connection.send("Input.dispatchKeyEvent", {...down, autoRepeat: true});
        } finally {
            await this.connection.send("Input.dispatchKeyEvent", {...event, type: "keyUp"});
        }
    }

    /**
     * Holds back the page's calls of a backend function: the backend gets them, in their order, once the test
     * releases them. Its answers come later than the page can tell, a point in time between a click and its answer.
     */
    async holdBackendCalls(name: string): Promise<HeldBackendCalls> {
        const key = JSON.stringify(name);
        await this.evaluate(`(() => {
            const backend = globalThis.nui_rpc.backend;
            const call = backend[${key}];
            const held = [];
            globalThis.__heldBackendCalls ??= {};
            globalThis.__heldBackendCalls[${key}] = {
                held,
                release() {
                    backend[${key}] = call;
                    for (const args of held.splice(0))
                        call(...args);
                },
            };
            backend[${key}] = (...args) => held.push(args);
        })()`);
        const calls = `globalThis.__heldBackendCalls[${key}]`;
        return {
            waitForHeld: async (count: number, options: WaitOptions = {}) => {
                await this.waitFor(`${calls}.held.length >= ${count}`, `${count} held calls of ${name}`, options);
            },
            heldArguments: () => this.evaluate<unknown[][]>(`JSON.parse(JSON.stringify(${calls}.held))`),
            release: async () => {
                await this.evaluate(`${calls}.release()`);
            },
            answer: async (index: number, value: unknown) => {
                await this.evaluate(`(() => {
                    const [first] = ${calls}.held[${index}];
                    const callbackId = typeof first === "string" ? first : first.callbackId;
                    globalThis.nui_rpc.frontend[callbackId](${JSON.stringify(value)});
                })()`);
            },
        };
    }

    /** holdBackendCalls() of the only function whose name ends like that, such as one of the only session. */
    async holdOnlyBackendCalls(nameEnd: string): Promise<HeldBackendCalls> {
        const names = await this.evaluate<string[]>(
            `Object.keys(nui_rpc.backend).filter((name) => name.endsWith(${JSON.stringify(nameEnd)}))`,
        );
        if (names.length !== 1)
            throw new Error(`${names.length} functions end with ${nameEnd}`);
        return this.holdBackendCalls(names[0]);
    }

    /**
     * Holds back the calls of every function whose name ends like that, also of functions that do not exist, such as
     * those of a session that still connects or that lost its server. Resolves with the way to let them through.
     */
    async holdFutureBackendCalls(nameEnd: string): Promise<HeldFutureCalls> {
        const key = JSON.stringify(nameEnd);
        await this.evaluate(`(() => {
            const rpc = globalThis.nui_rpc;
            const backend = rpc.backend;
            const held = [];
            globalThis.__heldFutureCalls ??= {};
            globalThis.__heldFutureCalls[${key}] = {
                held,
                release() {
                    rpc.backend = backend;
                    for (const [name, args] of held.splice(0))
                        backend[name]?.(...args);
                },
            };
            rpc.backend = new Proxy(backend, {
                get: (functions, name) =>
                    typeof name === "string" && name.endsWith(${key})
                        ? (...args) => held.push([name, args])
                        : functions[name],
            });
        })()`);
        const calls = `globalThis.__heldFutureCalls[${key}]`;
        return {
            waitForHeld: async (count: number, options: WaitOptions = {}) => {
                await this.waitFor(`${calls}.held.length >= ${count}`, `${count} held calls of ...${nameEnd}`, options);
            },
            heldCount: () => this.evaluate<number>(`${calls}.held.length`),
            answerFirst: async (value: unknown) => {
                await this.evaluate(`(() => {
                    const [, [first]] = ${calls}.held.shift();
                    const callbackId = typeof first === "string" ? first : first.callbackId;
                    globalThis.nui_rpc.frontend[callbackId](${JSON.stringify(value)});
                })()`);
            },
            release: async () => {
                await this.evaluate(`${calls}.release()`);
            },
        };
    }

    /** The open dialogs as a part of an error message: they usually explain why something did not happen. */
    async openDialogsNote(): Promise<string> {
        const dialogs = await this.evaluate<string[]>("__systemTest.openDialogs()");
        return dialogs.length === 0 ? "" : `\nopen dialogs: ${dialogs.join(", ")}`;
    }
}

/** What the cursor shows during a drag. "none" drops nothing. */
export type DropEffect = "copy" | "move" | "link" | "none";

/** A drag that is under way, see PageElement.startDrag(). */
export class Drag {
    private readonly page: Page;
    private readonly data: object;
    private position: {x: number; y: number};
    private held: string[] = [];

    constructor(page: Page, data: object, position: {x: number; y: number}) {
        this.page = page;
        this.data = data;
        this.position = position;
    }

    /** Moves the drag over the target, with modifiers held: ["Control"]. Resolves what the cursor shows there. */
    async over(target: PageElement, held: string[] = []): Promise<DropEffect> {
        this.position = await target.actionPoint("drag onto");
        this.held = held;
        await this.send("dragEnter");
        await this.send("dragOver");
        return this.page.evaluate<DropEffect>("__systemTest.dropEffect()");
    }

    /** Lets go where the drag is. */
    async drop(): Promise<void> {
        await this.send("drop");
        await this.page.endDrag(this.position.x, this.position.y);
    }

    private send(type: "dragEnter" | "dragOver" | "drop"): Promise<void> {
        return this.page.sendDragEvent(type, this.position.x, this.position.y, this.data, this.held);
    }
}

/** An element of the page that is looked up anew by everything that is done with it. */
export class PageElement {
    private readonly page: Page;
    private readonly spec: ElementSpec;

    constructor(page: Page, spec: ElementSpec) {
        this.page = page;
        this.spec = spec;
    }

    toString(): string {
        return describe(this.spec);
    }

    /** JavaScript that evaluates to the element in the page, null while nothing matches: for Page.evaluate and waitFor. */
    lookup(): string {
        return `__systemTest.first(${this.specText()})`;
    }

    /** An element inside this one. */
    element(css: string, text?: string): PageElement {
        return new PageElement(this.page, {css, text, within: this.spec});
    }

    /** The match of that index among the matches of this element, counted from 0. */
    at(index: number): PageElement {
        return new PageElement(this.page, {...this.spec, index});
    }

    /** An element inside this one by its test id. */
    byTestId(id: string, attributes: Record<string, string> = {}): PageElement {
        return this.element(byTestId(id, attributes));
    }

    /**
     * Clicks with the real mouse once the element is visible, enabled, not covered and no longer moving. A click that
     * would land beside the element, because it moved in the last moment, reaches nothing and is aimed again.
     */
    async click(options: WaitOptions = {}, button: MouseButton = "left"): Promise<void> {
        await this.aimAndPress("click", options, (x, y) => this.page.clickAt(x, y, button));
    }

    /** Double clicks with the real mouse once the element can be clicked, see click(). */
    async doubleClick(options: WaitOptions = {}): Promise<void> {
        await this.aimAndPress("double click", options, (x, y) => this.page.doubleClickAt(x, y));
    }

    /**
     * Clicks this element and then `next` in one task of the page, with DOM clicks: nothing the first click starts can
     * get on before the second, which the real mouse would allow. Both have to be in the page.
     */
    async clickTogetherWith(next: PageElement): Promise<void> {
        await this.page.evaluate(`(() => {
            const elements = [${this.specText()}, ${next.specText()}].map((spec) => __systemTest.resolveAll(spec)[0]);
            if (elements.some((element) => element === undefined))
                throw new Error("an element to click is not in the page");
            for (const element of elements)
                element.click();
        })()`);
    }

    /** Starts a drag of this element with the real mouse. Fails when the page does not let it be dragged. */
    async startDrag(options: WaitOptions = {}): Promise<Drag> {
        const point = await this.actionPoint("drag", options);
        const data = await this.page.beginDrag(point.x, point.y, options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds);
        return new Drag(this.page, data, point);
    }

    /** Drags this element onto the target and lets go there, see Drag.over(). Resolves what the cursor showed. */
    async dragOnto(target: PageElement, held: string[] = []): Promise<DropEffect> {
        const drag = await this.startDrag();
        const effect = await drag.over(target, held);
        await drag.drop();
        return effect;
    }

    /**
     * The element's center once it is visible, enabled, not covered and no longer moving.
     *
     * @param action Names what it is for in the error of a timeout.
     */
    async actionPoint(action: string, options: WaitOptions = {}): Promise<{x: number; y: number}> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const point = await this.call<{ok: boolean; x: number; y: number; reason: string}>("waitForAction", timeout);
        if (!point.ok)
            throw new TimeoutError(`waited ${timeout} ms to ${action} ${this}: ${point.reason}${await this.page.openDialogsNote()}`);
        return {x: point.x, y: point.y};
    }

    /** Moves the real mouse onto the element's center once it is visible, not covered and no longer moving. */
    async hover(options: WaitOptions = {}): Promise<void> {
        const point = await this.actionPoint("hover", options);
        await this.page.moveMouseTo(point.x, point.y);
    }

    /** Clicks with the right mouse button, see click(). */
    rightClick(options: WaitOptions = {}): Promise<void> {
        return this.click(options, "right");
    }

    /** Whether the element is in the page right now, shown or not. */
    async exists(): Promise<boolean> {
        return (await this.count()) > 0;
    }

    /** How many elements match right now. */
    count(): Promise<number> {
        return this.page.evaluate<number>(`__systemTest.resolveAll(${this.specText()}).length`);
    }

    /** The texts of all matches right now. */
    texts(): Promise<string[]> {
        return this.page.evaluate<string[]>(`__systemTest.resolveAll(${this.specText()}).map(__systemTest.textOf)`);
    }

    /** Where all matches are in the viewport right now, and their sizes. */
    boxes(): Promise<Box[]> {
        return this.page.evaluate<Box[]>(
            `__systemTest.resolveAll(${this.specText()}).map((element) => {
                const {x, y, width, height} = element.getBoundingClientRect();
                return {x, y, width, height};
            })`,
        );
    }

    /** One attribute of all matches right now, null where an element has none of that name. */
    attributes(name: string): Promise<Array<string | null>> {
        return this.page.evaluate<Array<string | null>>(
            `__systemTest.resolveAll(${this.specText()}).map((element) => element.getAttribute(${JSON.stringify(name)}))`,
        );
    }

    /** Waits for the element to exist and resolves its attribute, null when it has none of that name. */
    async attribute(name: string, options: WaitOptions = {}): Promise<string | null> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const result = await this.call<{ok: boolean; value: string | null}>("waitForElementAttribute", name, timeout);
        if (!result.ok)
            throw new TimeoutError(`waited ${timeout} ms for ${this}: no element matches${await this.page.openDialogsNote()}`);
        return result.value;
    }

    /**
     * Whether the element has the attribute, whatever its value. That is how the frontend renders a boolean state:
     * the attribute is there while the state is true.
     */
    async hasAttribute(name: string, options: WaitOptions = {}): Promise<boolean> {
        return (await this.attribute(name, options)) !== null;
    }

    /** Waits until the attribute of the element has the value, or with a boolean until it is there or gone. */
    async waitForAttribute(name: string, expected: string | boolean, options: WaitOptions = {}): Promise<void> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const result = await this.call<{ok: boolean; exists: boolean; actual: string | null}>("waitForAttributeValue", name, expected, timeout);
        if (result.ok)
            return;
        const found = result.exists ? `it is ${JSON.stringify(result.actual)}` : "no element matches";
        const wanted = typeof expected === "boolean" ? `${name} to be ${expected ? "set" : "gone"}` : `${name}="${expected}"`;
        throw new TimeoutError(`waited ${timeout} ms for ${wanted} on ${this}, ${found}${await this.page.openDialogsNote()}`);
    }

    /** Waits until the computed style of the element has the value for the property. */
    async waitForStyle(property: string, expected: string, options: WaitOptions = {}): Promise<void> {
        await this.page.waitFor<boolean>(
            `(() => { const element = __systemTest.resolveAll(${this.specText()})[0];
                return element && getComputedStyle(element).getPropertyValue(${JSON.stringify(property)}) === ${JSON.stringify(expected)}
                    ? true : null; })()`,
            `${property}: ${expected} on ${this}`,
            options,
        );
    }

    /** The value the computed style of the element has for the property right now. */
    style(property: string): Promise<string> {
        return this.page.evaluate<string>(`getComputedStyle(${this.lookup()}).getPropertyValue(${JSON.stringify(property)})`);
    }

    /** Whether the element is shown right now, false also when nothing matches. */
    isVisible(): Promise<boolean> {
        return this.page.evaluate<boolean>(`__systemTest.visible(${this.lookup()})`);
    }

    /** Waits until the element is shown, or is in the page without being shown. For one to be gone see waitForCount(). */
    async waitForVisible(expected: boolean, options: WaitOptions = {}): Promise<void> {
        await this.page.waitFor<boolean>(
            `(() => { const element = ${this.lookup()};
                return element ? __systemTest.visible(element) === ${expected} : null; })()`,
            `${this} to be in the page and ${expected ? "shown" : "hidden"}`,
            options,
        );
    }

    /**
     * Waits until the text of a match mentions every part as a whole word, wherever it says so, and resolves the text.
     */
    waitForMention(parts: string[], options: MentionOptions = {}): Promise<string> {
        return this.waitForMentionIn("__systemTest.wordsOf(element)", "the text", parts, options);
    }

    /** waitForMention for an attribute of the element, such as its tooltip. */
    waitForAttributeMention(name: string, parts: string[], options: MentionOptions = {}): Promise<string> {
        return this.waitForMentionIn(`element.getAttribute(${JSON.stringify(name)}) ?? ""`, name, parts, options);
    }

    private waitForMentionIn(text: string, where: string, parts: string[], options: MentionOptions): Promise<string> {
        const patternsOf = (texts: string[]) => JSON.stringify(texts.map((part) => mentionPattern(part).source));
        const without = options.without ?? [];
        return this.page.waitFor<string>(
            `__systemTest.resolveAll(${this.specText()}).map((element) => ${text})
                .find((text) => text !== "" && ${patternsOf(parts)}.every((pattern) => new RegExp(pattern).test(text))
                    && !${patternsOf(without)}.some((pattern) => new RegExp(pattern).test(text)))`,
            `${where} of ${this} to mention ${JSON.stringify(parts)}`
                + (without.length > 0 ? ` and not ${JSON.stringify(without)}` : ""),
            options,
        );
    }

    /** Waits until the element has the class, whatever other classes it has. */
    async waitForClass(name: string, options: WaitOptions = {}): Promise<void> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const result = await this.call<{ok: boolean; exists: boolean; actual: string | null}>("waitForClass", name, timeout);
        if (result.ok)
            return;
        const found = result.exists ? `its classes are ${JSON.stringify(result.actual)}` : "no element matches";
        throw new TimeoutError(`waited ${timeout} ms for the class "${name}" on ${this}, ${found}${await this.page.openDialogsNote()}`);
    }

    /** Waits until exactly that many elements match: 0 waits for the element to be gone. */
    async waitForCount(expected: number, options: WaitOptions = {}): Promise<void> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const result = await this.call<{ok: boolean; actual: number}>("waitForCount", expected, timeout);
        if (!result.ok)
            throw new TimeoutError(
                `waited ${timeout} ms for ${expected} of ${this}, there are ${result.actual}${await this.page.openDialogsNote()}`,
            );
    }

    /** Presses where the element is, until the press reached it. The application sees that press alone. */
    private async aimAndPress(action: string, options: WaitOptions, press: (x: number, y: number) => Promise<void>): Promise<void> {
        const timeout = options.timeoutMilliseconds ?? defaultPageTimeoutMilliseconds;
        const deadline = performance.now() + timeout;
        let reason = "it moved away from the mouse each time";
        let remaining = timeout;
        while (remaining > 0) {
            const point = await this.call<{ok: boolean; x: number; y: number; reason: string}>("aimPress", remaining);
            if (!point.ok) {
                reason = point.reason;
                break;
            }
            await press(point.x, point.y);
            // A press that ends the application got there.
            if (this.page.disconnected || (await this.page.evaluate<boolean>("__systemTest.takePressResult()")))
                return;
            remaining = deadline - performance.now();
        }
        throw new TimeoutError(`waited ${timeout} ms to ${action} ${this}: ${reason}${await this.page.openDialogsNote()}`);
    }

    private specText(): string {
        return JSON.stringify(this.spec);
    }

    /** Calls a function of the toolkit with this element first. */
    private call<Result>(toolkitFunction: string, ...argumentList: unknown[]): Promise<Result> {
        const argumentTexts = [this.specText(), ...argumentList.map((argument) => JSON.stringify(argument))];
        return this.page.evaluate<Result>(`__systemTest.${toolkitFunction}(${argumentTexts.join(", ")})`);
    }
}

/** Whatever has a page that can be controlled, such as an application. */
export interface PageOwner {
    readonly page: Page;
}
