/**
 * Loads the showcase of the app window. Called from C++, see sections/app_window.cpp.
 */
const mount = async (host) => {
    try {
        const showcase = await import('./showcase/layers.js');
        showcase.mount(host);
    } catch (error) {
        console.error('the showcase cannot be loaded', error);
        host.hidden = true;
    }
};

globalThis.nuiSftpShowcase = { mount };
