// Starts the app from a page without a server: embed_app.py puts this and the packed files of the app into the page.
// Replaces the two functions of app_frame.js that fetch something.
(() => {
    const packed = JSON.parse(document.getElementById('embedded-app').textContent);
    const addresses = new Map();

    const unpack = async (name) => {
        const bytes = Uint8Array.from(atob(packed[name].content), (letter) => letter.charCodeAt(0));
        return new Response(new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip')));
    };
    const unpackText = async (name) => (await unpack(name)).text();

    const isText = (name) => /\.(js|css)$/.test(name);

    // The text with every packed file it names replaced by the address of that file.
    const withAddresses = async (text) => {
        const names = new Set();
        for (const [, quoted, inStyle] of text.matchAll(/["'=](?:\.\/)+([\w.-]+\.js)\b|url\(([\w.-]+)\)/g))
            names.add(quoted ?? inStyle);
        for (const name of names) {
            const address = await addressOf(name);
            if (!address) continue;
            const pattern = name.replaceAll('.', '\\.');
            text = text
                .replace(new RegExp(`(["'=])(?:\\./)+${pattern}\\b`, 'g'), (_, before) => before + address)
                .replaceAll(`url(${name})`, `url(${address})`);
        }
        return text;
    };

    const addressOf = async (name) => {
        if (!Object.hasOwn(packed, name)) return undefined;
        if (!addresses.has(name)) {
            const content = isText(name)
                ? await withAddresses(await unpackText(name))
                : await (await unpack(name)).blob();
            addresses.set(name, URL.createObjectURL(new Blob([content], { type: packed[name].type })));
        }
        return addresses.get(name);
    };

    // Runs in the frame before the app does. The module of the app names icons and themes itself, so the addresses are
    // exchanged where it hands them to the browser.
    const redirect = (addressByName) => {
        const exchange = (value) => {
            const name = /(?:^|\/)((?:icons|themes|monaco)\/[\w./-]+)(?:\?.*)?$/.exec(String(value))?.[1];
            return name && Object.hasOwn(addressByName, name) ? addressByName[name] : value;
        };
        const exchangeStyle = (value) =>
            String(value).replace(
                /url\((["']?)((?:\.\/)+[^"')]+)\1\)/g,
                (_, quote, address) => `url("${exchange(address)}")`,
            );
        for (const [type, property] of [
            [HTMLImageElement, 'src'],
            [HTMLLinkElement, 'href'],
        ]) {
            const original = Object.getOwnPropertyDescriptor(type.prototype, property);
            Object.defineProperty(type.prototype, property, {
                ...original,
                set(value) {
                    original.set.call(this, exchange(value));
                },
            });
        }
        const setAttribute = Element.prototype.setAttribute;
        Element.prototype.setAttribute = function (name, value) {
            const exchanged =
                name === 'style' ? exchangeStyle(value) : /^(src|href)$/.test(name) ? exchange(value) : value;
            setAttribute.call(this, name, exchanged);
        };
        const setProperty = CSSStyleDeclaration.prototype.setProperty;
        CSSStyleDeclaration.prototype.setProperty = function (name, value, ...rest) {
            setProperty.call(this, name, exchangeStyle(value), ...rest);
        };
        const Worker = globalThis.Worker;
        globalThis.Worker = class extends Worker {
            constructor(address, ...rest) {
                super(exchange(address), ...rest);
            }
        };
        const load = globalThis.fetch;
        globalThis.fetch = (address, ...rest) =>
            String(address?.url ?? address).endsWith('index.wasm')
                ? parent.nuiSftpEmbeddedModule()
                : load(address, ...rest);
    };

    Object.assign(globalThis.nuiSftpAppFrame, {
        openApplication: async (frame) => {
            const assets = {};
            for (const name of Object.keys(packed))
                if (/^(icons|themes|monaco)\//.test(name)) assets[name] = await addressOf(name);
            globalThis.nuiSftpEmbeddedModule = async () =>
                new Response((await unpack('index.wasm')).body, { headers: { 'Content-Type': 'application/wasm' } });

            let page = await withAddresses(await unpackText('index.html'));
            for (const name of Object.keys(packed).filter((each) => each.endsWith('.css') && !each.includes('/'))) {
                const address = await addressOf(name);
                page = page.replaceAll(`href=./${name}`, `href=${address}`);
                // The loader of Parcel resolves the name next to the page and looks for a link with that address.
                page = page.replace(
                    new RegExp(`\\b\\w+\\("${name.replaceAll('.', '\\.')}"\\)`, 'g'),
                    () => `"${address}"`,
                );
            }
            page = page.replace(
                '<html lang=en>',
                (start) => `${start}<script>(${redirect})(${JSON.stringify(assets)})</script>`,
            );

            const loaded = new Promise((resolve) => frame.addEventListener('load', resolve, { once: true }));
            frame.srcdoc = page;
            await loaded;
            return unpackText('languages.json');
        },
        // The files are in the page already, so the button names no size.
        transferSize: () => Promise.reject(new Error('Nothing is transferred.')),
    });
})();
