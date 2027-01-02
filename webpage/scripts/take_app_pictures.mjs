#!/usr/bin/env node
// Takes the pictures of the section "A session, step by step" from the frontend that runs in the page itself: what is in
// them is the real interface, with the demo data of the simulated server.
//
// Usage: take_app_pictures.mjs <url of the built webpage> <output directory> [--only name,name] [--theme dark|light]
//
// The webpage has to be built with WEBPAGE_APP_BUNDLE and served. Needs a Chromium (CHROMIUM=<path>, default chromium).
// Writes <name>-dark.webp and <name>-light.webp at twice the size. walkthrough-window-<layout> is what the window shows
// before the start, in the layouts of AppDemo::placeWindow. Narrow windows get walkthrough-<step>, phones
// walkthrough-<step>-phone.
import { spawn } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { DevTools } from '../../scripts/screenshots/cdp.mjs';

const options = process.argv.slice(2);
const valueOf = (name) => (options.includes(name) ? options.splice(options.indexOf(name), 2)[1] : undefined);
const only = valueOf('--only')?.split(',');
const pickedTheme = valueOf('--theme');
const themes = pickedTheme ? [pickedTheme] : ['dark', 'light'];
const [url, outputArgument] = options;
if (!url || !outputArgument) {
    console.error('usage: take_app_pictures.mjs <url> <output directory> [--only name,name] [--theme dark|light]');
    process.exit(2);
}
const output = resolve(outputArgument);
mkdirSync(output, { recursive: true });

const sleep = (milliseconds) => new Promise((done) => setTimeout(done, milliseconds));
const quality = 88;
const session = '.terminal-session-visible ';
const LEFT = 0;
const RIGHT = 1;

const item = (column, text) => ({ selector: '.nui-file-grid-item-icons', text, column });
const favorite = (column, text) => ({ selector: '.nui-file-grid-places-item', text, column });
const files = (column) => ({ selector: '.nui-file-grid-icons', column });
const originChip = (column, text) => ({ selector: '.nui-file-grid-path-bar .nui-file-grid-origin-chip', text, column });
const tab = (text) => ({ selector: `${session}.lm-TabBar-tab`, text, textIn: '.lm-TabBar-tabLabel' });
const menuItem = (text) => ({
    selector: '.script-nui-popup-menu:not(.script-nui-popup-menu--measuring) .script-nui-popup-menu__item',
    text,
    textIn: '.script-nui-popup-menu__label',
});
const editorMode = (text) => ({ selector: `${session}[data-class=document-editor-modes] button`, text });

const split = (orientation, share, first, second) => ({
    type: 'split-area',
    orientation,
    sizes: [share, 1 - share],
    children: [first, second],
});
const tabs = (...widgets) => ({ type: 'tab-area', currentIndex: 0, widgets });
const filesArea = tabs('file-explorer', 'command-history', 'command-snippets');
const queueArea = tabs('operation-queue', 'file-tracking');
const desktopLayout = (share) => split('horizontal', 1 - share, split('vertical', 0.6, tabs('terminal'), queueArea), filesArea);

// Runs in the page. Only the window of the app is left, as large as the viewport. The app finds the given arrangement
// of its panels as its saved layout.
const prepare = async (layout) => {
    const style = document.createElement('style');
    style.textContent =
        'body > :not(main), main > :not(.walkthrough), .walkthrough > :not(.walkthrough__live), .walkthrough__live > ' +
        ':not(.walkthrough__window), .walkthrough__hint { display: none !important }' +
        'main { padding: 0 !important; margin: 0 !important }' +
        '.walkthrough { width: 100vw !important; margin: 0 !important; padding: 0 !important }' +
        '.walkthrough__live { display: block !important }' +
        '.app-frame { width: 100vw !important; height: 100vh !important; border: 0 !important;' +
        ' border-radius: 0 !important }' +
        '.app-frame__scaled { width: 100vw !important; height: 100vh !important; scale: 1 !important }';
    document.head.append(style);
    const emit = nuiSftpAppFrame.emit;
    nuiSftpAppFrame.emit = (frame, name, payload) => {
        if (layout && name.endsWith('StateHolder::load')) {
            const answer = JSON.parse(payload);
            const state = JSON.parse(answer.state);
            state.sessionLayouts.ssh.Workspace.main = layout;
            payload = JSON.stringify({ ...answer, state: JSON.stringify(state) });
        }
        emit(frame, name, payload);
    };
    document.querySelector('.walkthrough__start button').click();
};

class Window {
    constructor(devTools, size) {
        this.devTools_ = devTools;
        this.size_ = size;
    }

    frameCall(name, ...values) {
        const list = values.map((value) => JSON.stringify(value)).join(', ');
        return this.devTools_.evaluate(
            `nuiSftpAppFrame.${name}(document.querySelector('.app-frame iframe')${list ? ', ' + list : ''}) ?? null`,
        );
    }

    async isThere(query) {
        return (await this.frameCall('locate', JSON.stringify(query))) !== null;
    }

    async waitFor(query, isWanted = true, timeout = 15000) {
        const deadline = Date.now() + timeout;
        while ((await this.isThere(query)) !== isWanted) {
            if (Date.now() > deadline)
                throw new Error(`${isWanted ? 'not found' : 'still there'}: ${JSON.stringify(query)}`);
            await sleep(60);
        }
    }

    /** The page lifts its picture from the window once the app is set up. */
    async waitUntilStarted(timeout = 20000) {
        const deadline = Date.now() + timeout;
        while (!(await this.devTools_.evaluate("!!document.querySelector('.app-frame__cover--gone')"))) {
            if (Date.now() > deadline) throw new Error('The app did not start');
            await sleep(60);
        }
    }

    async act(kind, query) {
        await this.waitFor(query);
        await this.frameCall('act', kind, JSON.stringify(query));
        await sleep(180);
    }

    click(query) {
        return this.act('click', query);
    }

    // Answers the question of the app if there is one.
    async answer(button) {
        await sleep(500);
        const query = { selector: `dialog#ConfirmDialog[open] #ConfirmDialog_${button}` };
        if (await this.isThere(query)) await this.click(query);
    }

    async drag(from, to) {
        await this.act('dragStart', from);
        await this.act('dragOver', to);
        await this.act('drop', to);
    }

    async type(text) {
        for (const letter of text) await this.frameCall('type', letter);
    }

    inFrame(expression) {
        return this.devTools_.evaluate(
            `(() => { const page = document.querySelector('.app-frame iframe').contentDocument; return ${expression} })()`,
        );
    }

    async show(column, origin) {
        if (await this.isThere(originChip(column, origin))) return;
        await this.click(originChip(column));
        await this.click({
            selector: '.nui-file-grid-origin-menu-item:not(:disabled)',
            text: origin,
            textIn: '.nui-file-grid-origin-menu-item-label',
            column,
        });
        await this.waitFor(originChip(column, origin));
    }

    // A narrow column hides its places until they are asked for.
    async openFolder(column, name) {
        const places = { selector: '.nui-file-grid-head-tools > button', column };
        const isHidden = !(await this.isThere(favorite(column, name)));
        if (isHidden) await this.click(places);
        await this.click(favorite(column, name));
        await sleep(300);
        if (isHidden && (await this.isThere(favorite(column, name)))) await this.click(places);
    }

    async connect() {
        if (await this.isThere({ selector: `${session}.nui-file-grid-item-icons` })) return;
        await this.click({ selector: '.toolbar > button', text: 'Connect' });
        await this.waitFor({ selector: `${session}.nui-file-grid-item-icons` });
        if (await this.isThere(tab('Terminal')))
            await this.waitFor({ selector: `${session}.terminal-channel .xterm-screen` });
        await sleep(900);
        await this.openFolder(LEFT, 'website');
    }

    async run(command) {
        await this.click(tab('Terminal'));
        await this.click({ selector: `${session}.terminal-channel .xterm-screen` });
        await this.type(`${command}\r`);
        await sleep(300);
    }

    async openDocument(name) {
        await this.act('doubleClick', item(RIGHT, name));
        await this.waitFor({ selector: `${session}.document-editor .view-line span[class^=mtk]` }, true, 30000);
        await sleep(700);
    }

    /**
     * Writes a picture of an element in the window, or of all of it.
     * @param selector What to show. Several elements are shown together.
     */
    async picture(name, theme, selector, { top = 0, width, height } = {}) {
        await this.inFrame('page.activeElement?.blur()');
        await sleep(350);
        const clip = selector
            ? await this.inFrame(`(() => {
                const boxes = [...page.querySelectorAll(${JSON.stringify(selector)})]
                    .filter((each) => each.getClientRects().length).map((each) => each.getBoundingClientRect());
                if (!boxes.length) throw new Error('nothing matches ${selector.replaceAll("'", '"')}');
                const left = Math.min(...boxes.map((box) => box.left));
                const top = Math.min(...boxes.map((box) => box.top)) + ${top};
                return { x: Math.max(0, left), y: Math.max(0, top),
                    width: ${width ?? `Math.max(...boxes.map((box) => box.right)) - Math.max(0, left)`},
                    height: ${height ?? `Math.max(...boxes.map((box) => box.bottom)) - Math.max(0, top)`} };
              })()`)
            : { x: 0, y: 0, width: this.size_[0], height: this.size_[1] };
        const shot = await this.devTools_.send('Page.captureScreenshot', {
            format: 'webp',
            quality,
            clip: { ...clip, scale: 1 },
        });
        const path = join(output, `${name}-${theme}.webp`);
        writeFileSync(path, Buffer.from(shot.data, 'base64'));
        console.log(`${path} ${Math.round(clip.width)}x${Math.round(clip.height)} at 2x`);
    }
}

const listSizes = async (window) => {
    await window.run('cd /var/www/website');
    await window.run('du -sh *');
};

// What a phone shows of the window: a strip at its left side, the toolbar needs the rest. The panels of the step are in
// it, one below the other.
const phoneWidth = 520;
const phoneHeight = 780;
const wideWindow = 1120;
const panelsTop = 101;
const strip = (panels) => split('horizontal', phoneWidth / wideWindow, panels, tabs('command-history'));

// What the steps of the section show, each in a window of its own. The panels are arranged so that the ones the step is
// about have the room.
const transferLayouts = {
    tablet: split('vertical', 0.62, filesArea, queueArea),
    phone: strip(split('vertical', 0.68, filesArea, queueArea)),
};
const steps = {
    connect: {
        tablet: desktopLayout(0.64),
        phone: strip(split('vertical', 0.2, tabs('terminal'), split('vertical', 0.7, filesArea, queueArea))),
        phoneTop: 0,
        run: async () => {},
    },
    upload: {
        ...transferLayouts,
        run: async (window) => {
            await window.drag(item(LEFT, 'photos.zip'), files(RIGHT));
            await window.answer('yes');
            await window.waitFor(item(RIGHT, 'photos.zip'));
            await window.drag(item(LEFT, 'tour.mp4'), files(RIGHT));
            await window.answer('yes');
            await sleep(3600);
        },
    },
    terminal: {
        tablet: desktopLayout(0.5),
        phone: strip(split('vertical', 0.42, tabs('terminal'), filesArea)),
        run: listSizes,
    },
    'server-copy': {
        ...transferLayouts,
        run: async (window) => {
            await window.show(LEFT, 'Remote');
            await window.openFolder(LEFT, 'website');
            await window.act('doubleClick', item(RIGHT, 'backups'));
            await window.waitFor(item(RIGHT, '2026-12.tar.gz'));
            await window.drag(item(LEFT, 'images'), files(RIGHT));
            await window.click({ selector: 'dialog#ConfirmDialog[open] button', text: 'Copy' });
            await sleep(1900);
        },
    },
    editor: {
        tablet: split('horizontal', 0.56, tabs('terminal'), filesArea),
        phone: strip(split('vertical', 0.5, tabs('terminal'), filesArea)),
        run: async (window) => {
            await window.openDocument('index.html');
            await window.click(editorMode('Hex'));
            await sleep(700);
        },
    },
    synchronize: {
        tablet: desktopLayout(0.64),
        phone: desktopLayout(0.64),
        phonePart: '.terminal-session-visible .sync-dialog',
        run: async (window) => {
            await window.openFolder(LEFT, 'Home');
            await window.click(item(LEFT, 'website'));
            await window.act('doubleClick', item(RIGHT, '..'));
            await window.click(item(RIGHT, 'website'));
            await window.act('contextMenu', item(RIGHT, 'website'));
            await window.click(menuItem('Synchronize...'));
            await window.waitFor({ selector: `${session}.sync-dialog .sync-footer-summary` });
            await sleep(600);
        },
    },
};

// The sizes are those of stepImage in walkthrough.cpp.
const stepScenes = Object.entries(steps).flatMap(([step, { tablet, phone, phoneTop = panelsTop, phonePart, run }]) => {
    const name = `walkthrough-${step}`;
    const scene = (size, layout, pictureName, takePicture) => [
        pictureName,
        {
            size,
            layout,
            run: async (window, theme) => {
                await window.connect();
                await run(window);
                await takePicture(window, pictureName, theme);
            },
        },
    ];
    return [
        scene([wideWindow, 720], tablet, name, (window, pictureName, theme) => window.picture(pictureName, theme)),
        // The dialog is as wide as its window, which has to be as narrow as a phone then.
        phonePart
            ? scene([phoneWidth + 90, phoneHeight + 90], phone, `${name}-phone`, (window, pictureName, theme) =>
                  window.picture(pictureName, theme, phonePart, { width: phoneWidth, height: phoneHeight }),
              )
            : scene([wideWindow, phoneHeight + phoneTop], phone, `${name}-phone`, (window, pictureName, theme) =>
                  window.picture(pictureName, theme, 'body', { top: phoneTop, width: phoneWidth, height: phoneHeight }),
              ),
    ];
});

// Like the layouts of window_layout.cpp: the section shows these pictures in place of the app until it is started.
const windows = { large: [1900, 1000, 0.6], medium: [1580, 780, 0.692], low: [1580, 660, 0.692] };
const windowScenes = Object.entries(windows).map(([layout, [width, height, share]]) => {
    const name = `walkthrough-window-${layout}`;
    return [
        name,
        {
            size: [width, height],
            layout: desktopLayout(share),
            run: async (window, theme) => {
                await window.connect();
                await listSizes(window);
                await window.picture(name, theme);
            },
        },
    ];
});

// Every scene runs in a window of its own.
const scenes = [...windowScenes, ...stepScenes];

const port = 21000 + Math.floor(Math.random() * 20000);
const profile = mkdtempSync(join(output, '.profile-'));
const browser = spawn(
    process.env.CHROMIUM ?? 'chromium',
    [
        '--headless=new',
        `--remote-debugging-port=${port}`,
        `--user-data-dir=${profile}`,
        '--no-first-run',
        '--hide-scrollbars',
        // Emulating the scale would leave the terminal with the size of a screen that has none.
        '--force-device-scale-factor=2',
        '--use-angle=swiftshader',
        '--enable-unsafe-swiftshader',
        'about:blank',
    ],
    { stdio: 'ignore' },
);

let hasFailed = false;
try {
    const devTools = await DevTools.connect(port);
    await devTools.send('Page.enable');
    for (const theme of themes) {
        for (const [name, scene] of scenes) {
            if (only && !only.includes(name)) continue;
            const [width, height] = scene.size;
            await devTools.send('Emulation.setDeviceMetricsOverride', {
                width,
                height,
                deviceScaleFactor: 2,
                mobile: false,
            });
            await devTools.send('Emulation.setEmulatedMedia', {
                features: [{ name: 'prefers-color-scheme', value: theme }],
            });
            await devTools.send('Page.navigate', { url });
            await sleep(2500);
            await devTools.evaluate(`(${prepare})(${JSON.stringify(scene.layout ?? null)})`);
            const window = new Window(devTools, scene.size);
            await window.waitFor({ selector: '.toolbar > button', text: 'Connect' }, true, 60000);
            await window.waitUntilStarted();
            await sleep(1200);
            try {
                await scene.run(window, theme);
            } catch (error) {
                hasFailed = true;
                console.error(`${name} ${theme}: ${error.message}`);
                const shot = await devTools.send('Page.captureScreenshot', { format: 'webp', quality });
                writeFileSync(join(output, `failed-${name}-${theme}.webp`), Buffer.from(shot.data, 'base64'));
            }
        }
    }
    devTools.close();
} finally {
    browser.kill();
    await sleep(500);
    rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}
process.exit(hasFailed ? 1 : 0);
