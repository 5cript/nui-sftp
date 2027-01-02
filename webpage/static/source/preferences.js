/**
 * Remembers what the visitor picked. Reading window.localStorage throws when the browser blocks storage, which C++
 * cannot catch. Also shows a picked theme before the page module is loaded, so the ground does not flash.
 */
const grounds = { light: '#eef0f8', dark: '#05060a' };

const read = (name) => {
    try {
        return localStorage.getItem(name);
    } catch {
        return null;
    }
};

const write = (name, value) => {
    try {
        if (value === null)
            localStorage.removeItem(name);
        else
            localStorage.setItem(name, value);
    } catch {
        // Nothing is remembered then.
    }
};

// Lasts until the tab is closed. The state of the history entry would fit better, but a change of it while the page is
// left gets lost.
const readPlace = () => {
    try {
        return JSON.parse(sessionStorage.getItem('nui-sftp-place'));
    } catch {
        return null;
    }
};

const writePlace = (place) => {
    try {
        sessionStorage.setItem('nui-sftp-place', JSON.stringify(place));
    } catch {
        // The page starts at the top then.
    }
};

// The browser takes the first theme-color that applies, the ones in index.html follow the system.
const applyTheme = (theme) => {
    document.getElementById('picked-theme-color')?.remove();
    if (!Object.hasOwn(grounds, theme)) {
        delete document.documentElement.dataset.theme;
        return;
    }
    document.documentElement.dataset.theme = theme;
    const color = document.createElement('meta');
    color.id = 'picked-theme-color';
    color.name = 'theme-color';
    color.content = grounds[theme];
    document.head.prepend(color);
};

const theme = read('nui-sftp-theme');
if (theme !== null)
    applyTheme(theme);

globalThis.nuiSftpPreferences = { read, write, readPlace, writePlace, applyTheme };
