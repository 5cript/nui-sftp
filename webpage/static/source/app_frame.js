// What the walkthrough section needs from the browser to run the frontend of the app in an iframe and to show steps in
// it. The backend that answers the app is in C++, see frontend/app_demo.
(() => {
    const textOf = (element) => element?.textContent.replace(/\s+/g, ' ').trim() ?? '';
    // A session in the background keeps its place, it is only not visible.
    const isShown = (element) =>
        element.getClientRects().length !== 0 && getComputedStyle(element).visibility !== 'hidden';

    // The window the app is in. The offline copy of the page brings its own, which needs no server.
    const openApplication = async (frame) => {
        const loaded = new Promise((resolve) => frame.addEventListener('load', resolve, { once: true }));
        frame.src = './app/index.html';
        const response = await fetch('./app/languages.json');
        if (!response.ok) throw new Error(`languages.json: ${response.status}`);
        const [languages] = await Promise.all([response.text(), loaded]);
        // What a browser shows in place of a page that did not arrive belongs to another origin.
        if (!frame.contentDocument?.getElementById('scp-loader')) throw new Error('The page of the app is missing');
        return languages;
    };

    // The bytes the start transfers. They depend on whether the server compresses the module.
    const transferSize = async () => {
        const manifest = await (await fetch('./app/manifest.json')).json();
        const encoding = (await fetch('./app/index.wasm', { method: 'HEAD' })).headers.get('Content-Encoding');
        const sizes = manifest.firstLoad;
        return { br: sizes.brotli, gzip: sizes.gzip }[encoding] ?? sizes.bytes;
    };

    const findAll = (frame, { selector, text, textIn, column }) => {
        let root = frame.contentDocument;
        if (column >= 0) {
            const columns = [...root.querySelectorAll('.nui-file-grid-side')].filter(isShown);
            columns.sort((left, right) => left.getBoundingClientRect().left - right.getBoundingClientRect().left);
            root = columns[column];
        }
        return [...(root?.querySelectorAll(selector) ?? [])].filter(
            (element) =>
                isShown(element) && (!text || textOf(textIn ? element.querySelector(textIn) : element) === text),
        );
    };

    // Scrolls within the app only. scrollIntoView would move the page around it as well.
    const reveal = (element) => {
        for (let parent = element.parentElement; parent; parent = parent.parentElement) {
            const inner = element.getBoundingClientRect();
            const outer = parent.getBoundingClientRect();
            // The frame around the panels hides what does not fit, it is not meant to be scrolled.
            if (!/auto|scroll/.test(getComputedStyle(parent).overflowY)) continue;
            if (inner.top < outer.top) parent.scrollTop -= outer.top - inner.top;
            else if (inner.bottom > outer.bottom)
                parent.scrollTop += Math.min(inner.bottom - outer.bottom, inner.top - outer.top);
        }
    };

    const centreOf = (element) => {
        const bounds = element.getBoundingClientRect();
        return { clientX: bounds.left + bounds.width / 2, clientY: bounds.top + Math.min(bounds.height / 2, 200) };
    };

    // The app moves things into view within its window. Left alone, a browser moves the page around it too.
    const keepPageStill = (application) => {
        const prototype = application.Element.prototype;
        const focusable = application.HTMLElement.prototype;
        for (const [owner, name] of [
            [prototype, 'scrollIntoView'],
            [focusable, 'focus'],
        ]) {
            const original = owner[name];
            owner[name] = function (...values) {
                const root = document.documentElement;
                const top = scrollY;
                // Without its smooth scrolling the page moves right away, which can be taken back.
                root.style.scrollBehavior = 'auto';
                original.apply(this, values);
                if (scrollY !== top) scrollTo(scrollX, top);
                root.style.scrollBehavior = '';
            };
        }
    };

    // The events of the real pointer, at the point where it is drawn.
    const fire = (frame, element, type, options = {}) => {
        const view = frame.contentWindow;
        const isDrag = type.startsWith('drag') || type === 'drop';
        const isPointer = type.startsWith('pointer');
        const Event = isDrag ? view.DragEvent : isPointer ? view.PointerEvent : view.MouseEvent;
        element.dispatchEvent(
            new Event(type, {
                bubbles: true,
                cancelable: true,
                composed: true,
                view,
                button: 0,
                buttons: /down|drag/.test(type) ? 1 : 0,
                ...(isPointer ? { pointerId: 1, isPrimary: true, pointerType: 'mouse' } : {}),
                ...centreOf(element),
                ...options,
            }),
        );
    };

    const press = (frame, element, detail = 1) => {
        for (const type of ['pointerdown', 'mousedown']) fire(frame, element, type, { detail });
        const focusable = element.closest('input, textarea, button, [tabindex]');
        focusable?.focus({ preventScroll: true });
        for (const type of ['pointerup', 'mouseup', 'click']) fire(frame, element, type, { detail });
    };

    let dragged;

    const actions = {
        click: press,
        doubleClick: (frame, element) => {
            press(frame, element, 1);
            press(frame, element, 2);
            fire(frame, element, 'dblclick', { detail: 2 });
        },
        clear: (frame, element) => {
            element.value = '';
            element.dispatchEvent(new frame.contentWindow.InputEvent('input', { bubbles: true }));
        },
        contextMenu: (frame, element) => {
            fire(frame, element, 'pointerdown', { button: 2, buttons: 2 });
            fire(frame, element, 'contextmenu', { button: 2 });
        },
        dragStart: (frame, element) => {
            press(frame, element);
            dragged = { element, data: new frame.contentWindow.DataTransfer() };
            fire(frame, element, 'dragstart', { dataTransfer: dragged.data });
        },
        dragOver: (frame, element) => {
            fire(frame, element, 'dragenter', { dataTransfer: dragged.data });
            fire(frame, element, 'dragover', { dataTransfer: dragged.data });
        },
        drop: (frame, element) => {
            fire(frame, element, 'dragover', { dataTransfer: dragged.data });
            fire(frame, element, 'drop', { dataTransfer: dragged.data });
            if (dragged.element.isConnected) fire(frame, dragged.element, 'dragend', { dataTransfer: dragged.data });
            dragged = undefined;
        },
    };

    globalThis.nuiSftpAppFrame = {
        openApplication,
        transferSize,

        // Stands in for the object the native window gives the app. Values are parsed by the iframe, the app tells
        // arrays from objects with its own Array.
        connect: (frame, onCall) => {
            const application = frame.contentWindow;
            keepPageStill(application);
            const backend = new Proxy(
                {},
                {
                    get:
                        (_, name) =>
                        (...values) =>
                            onCall(String(name), JSON.stringify(values)),
                },
            );
            application.nui_rpc = { frontend: {}, backend, tempId: 0, initialized: true, engine: 'chromium' };
        },

        emit: (frame, name, payload) => {
            const application = frame.contentWindow;
            const receiver = application?.nui_rpc?.frontend[name];
            if (receiver) receiver(application.JSON.parse(payload));
        },

        // How much of the app has arrived, in percent. 100 once its window is built, -1 when its module did not arrive.
        progress: (frame) => {
            const page = frame.contentDocument;
            if (page?.querySelector('.toolbar')) return 100;
            if (textOf(page?.getElementById('scp-loader__text')).startsWith('Failed')) return -1;
            // A compressed module has more bytes than the server announced.
            return Math.min(99, parseFloat(page?.getElementById('scp-loader__fill')?.style.width) || 0);
        },

        mode: (frame) => frame.contentDocument?.documentElement.dataset.theme ?? '',

        // The button the app switches its mode with.
        switchMode: (frame) => {
            frame.contentDocument?.querySelector('.toolbar-notifications')?.previousElementSibling?.click();
        },

        // Where the target of an action is, in the coordinates of the iframe. Scrolled into view when it is not.
        locate: (frame, query) => {
            const element = findAll(frame, JSON.parse(query)).at(0);
            if (!element) return undefined;
            reveal(element);
            const { clientX, clientY } = centreOf(element);
            return [clientX, clientY];
        },

        act: (frame, kind, query) => {
            const element = findAll(frame, JSON.parse(query)).at(0);
            if (element) actions[kind](frame, element);
            return !!element;
        },

        // Types into what has the focus, the way a keyboard does it for the terminal.
        type: (frame, text) => {
            const view = frame.contentWindow;
            const target = frame.contentDocument.activeElement;
            if (text === '\r') {
                const key = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true };
                target.dispatchEvent(new view.KeyboardEvent('keydown', key));
                target.dispatchEvent(new view.KeyboardEvent('keyup', key));
                return;
            }
            // The terminal reads the event, a text field its value.
            if (target.matches('input, textarea:not(.xterm-helper-textarea)')) target.value += text;
            target.dispatchEvent(new view.InputEvent('input', { data: text, inputType: 'insertText', bubbles: true }));
        },

        // Tells when a person uses the window, and when they want to leave it with the keyboard. Scrolling is no use, the
        // page moves with it as well.
        watchInput: (frame, onUse, onLeave) => {
            const view = frame.contentWindow;
            for (const type of ['pointerdown', 'keydown'])
                view.addEventListener(type, (event) => event.isTrusted && onUse(), { capture: true, passive: true });
            view.addEventListener(
                'keydown',
                (event) => {
                    if (event.key !== 'F6') return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    onLeave();
                },
                { capture: true },
            );
        },
    };
})();
