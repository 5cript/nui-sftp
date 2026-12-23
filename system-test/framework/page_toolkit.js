// Helpers the tests install into the page of the application as __systemTest. Page and PageElement drive them from
// Node. An element arrives here as a plain object:
//   {css, text?, index?, within?}   text is an exact match of the trimmed text, index picks one of the matches,
//                                   within is another such object
(() => {
    const version = 1;
    if (globalThis.__systemTest?.version === version)
        return;

    const changeWaitLimitMilliseconds = 50;
    const frameLimitMilliseconds = 32;

    const sleep = (milliseconds) => new Promise((resolve) => setTimeout(resolve, milliseconds));

    /** Resolves at the next DOM change, at the latest after the limit. */
    const nextChange = (limitMilliseconds) =>
        new Promise((resolve) => {
            const finish = () => {
                observer.disconnect();
                clearTimeout(timer);
                resolve();
            };
            const observer = new MutationObserver(finish);
            const timer = setTimeout(finish, limitMilliseconds);
            observer.observe(document, {subtree: true, childList: true, attributes: true, characterData: true});
        });

    /**
     * Runs the probe until it returns something truthy or the time is over. A probe that throws counts as "not yet",
     * so it can read through elements that do not exist so far.
     */
    const waitFor = async (probe, timeoutMilliseconds) => {
        const deadline = performance.now() + timeoutMilliseconds;
        const attempt = async () => {
            try {
                return {value: await probe(), error: null};
            } catch (error) {
                return {value: null, error: String(error?.message ?? error)};
            }
        };
        let last = await attempt();
        while (!last.value && performance.now() < deadline) {
            await nextChange(Math.min(changeWaitLimitMilliseconds, Math.max(1, deadline - performance.now())));
            last = await attempt();
        }
        return {ok: !!last.value, value: last.value, error: last.error};
    };

    const textOf = (element) => (element?.textContent ?? "").replace(/\s+/g, " ").trim();

    /** The text with a space between neighbouring elements, whose words textContent runs together. */
    const wordsOf = (element) => {
        const nodes = document.createTreeWalker(element, NodeFilter.SHOW_TEXT);
        const texts = [];
        while (nodes.nextNode())
            texts.push(nodes.currentNode.data);
        return texts.join(" ").replace(/\s+/g, " ").trim();
    };

    const visible = (element) => {
        if (!element?.isConnected)
            return false;
        const box = element.getBoundingClientRect();
        return box.width > 0 && box.height > 0 && element.checkVisibility({visibilityProperty: true});
    };

    const describe = (element) => {
        const testId = element.getAttribute("data-test-id");
        const id = element.id ? `#${element.id}` : "";
        const name = testId ? `[data-test-id="${testId}"]` : [...element.classList].map((entry) => `.${entry}`).join("");
        return `<${element.tagName.toLowerCase()}${id}${name}>`;
    };

    const resolveAll = (spec) => {
        const roots = spec.within ? resolveAll(spec.within) : [document];
        const found = roots
            .flatMap((root) => [...root.querySelectorAll(spec.css)])
            .filter((element) => typeof spec.text !== "string" || textOf(element) === spec.text);
        if (typeof spec.index !== "number")
            return found;
        return spec.index < found.length ? [found[spec.index]] : [];
    };

    const first = (spec) => resolveAll(spec)[0] ?? null;

    /** Where a real click on the element would land, or why it cannot be clicked yet. */
    const actionPoint = (spec) => {
        const candidates = resolveAll(spec);
        if (candidates.length === 0)
            return {ready: false, reason: "no element matches"};
        const element = candidates.find(visible);
        if (!element)
            return {ready: false, reason: `${candidates.length} element(s) match, none is visible`};
        if (element.disabled || element.getAttribute("aria-disabled") === "true")
            return {ready: false, reason: `${describe(element)} is disabled`};
        element.scrollIntoView({block: "nearest", inline: "nearest", behavior: "instant"});
        const box = element.getBoundingClientRect();
        const x = box.left + box.width / 2;
        const y = box.top + box.height / 2;
        const hit = document.elementFromPoint(x, y);
        if (!hit || !element.contains(hit))
            return {ready: false, reason: `${describe(element)} is covered by ${hit ? describe(hit) : "nothing"}`};
        return {ready: true, element, x, y};
    };

    const nextFrame = () => Promise.race([new Promise((resolve) => requestAnimationFrame(resolve)), sleep(frameLimitMilliseconds)]);

    /**
     * Resolves once a whole rendering step ran: animation frame callbacks come before that frame's layout and its
     * resize observers, whose changes the second frame's callbacks see.
     */
    const afterRendering = async () => {
        await nextFrame();
        await nextFrame();
    };

    /** Waits until the element is visible, enabled, on top and has stopped moving, then returns its center. */
    const waitForAction = async (spec, timeoutMilliseconds) => {
        let reason = "";
        const result = await waitFor(async () => {
            const before = actionPoint(spec);
            if (!before.ready) {
                reason = before.reason;
                return null;
            }
            await afterRendering();
            const after = actionPoint(spec);
            if (!after.ready) {
                reason = after.reason;
                return null;
            }
            if (before.element !== after.element || before.x !== after.x || before.y !== after.y) {
                reason = `${describe(after.element)} is still moving`;
                return null;
            }
            return {x: after.x, y: after.y};
        }, timeoutMilliseconds);
        return result.ok ? {ok: true, ...result.value} : {ok: false, reason};
    };

    /** Waits for the element to exist, then resolves its attribute, null when it has none of that name. */
    const waitForElementAttribute = async (spec, name, timeoutMilliseconds) => {
        const found = await waitFor(() => first(spec), timeoutMilliseconds);
        return found.ok ? {ok: true, value: found.value.getAttribute(name)} : {ok: false};
    };

    /** A text is the value to wait for, a boolean whether the element has the attribute at all. */
    const waitForAttributeValue = async (spec, name, expected, timeoutMilliseconds) => {
        const reached = (element) =>
            typeof expected === "boolean" ? element.hasAttribute(name) === expected : element.getAttribute(name) === expected;
        const result = await waitFor(() => reached(first(spec)), timeoutMilliseconds);
        const element = first(spec);
        return {ok: result.ok, exists: element !== null, actual: element?.getAttribute(name) ?? null};
    };

    /** Waits until the element has the class among its classes. */
    const waitForClass = async (spec, name, timeoutMilliseconds) => {
        const result = await waitFor(() => first(spec).classList.contains(name), timeoutMilliseconds);
        const element = first(spec);
        return {ok: result.ok, exists: element !== null, actual: element?.getAttribute("class") ?? null};
    };

    const waitForCount = async (spec, expected, timeoutMilliseconds) => {
        const result = await waitFor(() => resolveAll(spec).length === expected, timeoutMilliseconds);
        return {ok: result.ok, actual: resolveAll(spec).length};
    };

    /**
     * Drags the first element of `source` onto that of `target` with drag events made here, in one task. Resolves the
     * drop effect the target chose. Like a browser, it drops nothing when that is "none".
     */
    const dragOnto = (source, target, modifiers) => {
        const [from, onto] = [source, target].map(first);
        if (!from || !onto)
            throw new Error(`${from ? "the target" : "the source"} of the drag is not in the page`);
        const dataTransfer = new DataTransfer();
        // Chromium ignores the drop effect of a data transfer that a script made.
        Object.defineProperty(dataTransfer, "dropEffect", {value: "none", writable: true});
        const send = (element, type) =>
            element.dispatchEvent(new DragEvent(type, {bubbles: true, cancelable: true, dataTransfer, ...modifiers}));
        if (!send(from, "dragstart"))
            throw new Error(`${describe(from)} cannot be dragged`);
        send(onto, "dragover");
        const {dropEffect} = dataTransfer;
        send(onto, dropEffect === "none" ? "dragleave" : "drop");
        send(from, "dragend");
        return dropEffect;
    };

    /** The dialogs that are open, with their texts: what usually explains why something did not happen. */
    const openDialogs = () => [...document.querySelectorAll("dialog[open]")].map((dialog) => `${describe(dialog)} "${textOf(dialog)}"`);

    globalThis.__systemTest = {
        version,
        waitFor,
        textOf,
        wordsOf,
        visible,
        resolveAll,
        first,
        waitForAction,
        waitForElementAttribute,
        waitForAttributeValue,
        waitForClass,
        waitForCount,
        dragOnto,
        openDialogs,
    };
})();
