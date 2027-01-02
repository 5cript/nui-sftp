// Drives a running CEF build of nui-sftp through the screenshot scenes and writes one raw PNG per scene.
// Started by take.sh, which prepares the demo profile, the demo files and the app. Run it alone against an
// instance take.sh left running (--keep-running) to iterate on a scene.
//
// Usage: node drive.mjs --port <debug port> --output <raw png directory> [--scenes a,b] [--width 1900]
//        [--height 1000] [--scale 1] [--mode dark] [--home /home/demo] [--remote-root /home/sftpuser/demo]
//        [--remote-user sftpuser] [--remote-host 192.168.178.70] [--remote-port 5000] [--ftp-port 5021]
//        [--server-name <name>]
import { mkdirSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { DevTools } from './cdp.mjs';

const scriptDirectory = dirname(fileURLToPath(import.meta.url));

const { values: options } = parseArgs({
    options: {
        port: { type: 'string' },
        output: { type: 'string' },
        scenes: { type: 'string', default: '' },
        width: { type: 'string', default: '1900' },
        height: { type: 'string', default: '1000' },
        scale: { type: 'string', default: '1' },
        mode: { type: 'string', default: 'dark' },
        home: { type: 'string', default: '/home/demo' },
        'remote-root': { type: 'string', default: '/home/sftpuser/demo' },
        'remote-user': { type: 'string', default: 'sftpuser' },
        'remote-host': { type: 'string', default: '192.168.178.70' },
        'remote-port': { type: 'string', default: '5000' },
        'ftp-port': { type: 'string', default: '5021' },
        'server-name': { type: 'string', default: '' },
    },
});
if (!options.port || !options.output) {
    console.error('usage: node drive.mjs --port <debug port> --output <directory> [options], see the header');
    process.exit(2);
}

const serverName = 'demo-server';
const shellName = 'Local Shell';
const ftpName = 'file-server';
const ftpsName = 'archive';
const ftpTabTitle = `anonymous@${options['remote-host']}:${options['ftp-port']}`;
const layoutName = 'Workspace';
const home = options.home;
const remoteRoot = options['remote-root'];
const remoteHome = `/home/${options['remote-user']}`;
const remoteRootFromHome = remoteRoot.startsWith(`${remoteHome}/`) ? `~${remoteRoot.slice(remoteHome.length)}` : remoteRoot;
const sshTabTitle = `${options['remote-user']}@${options['server-name'] || options['remote-host']}:${options['remote-port']}`;
const presetFolders = ['Docker', 'Git', 'systemd', 'Kubernetes', 'Networking', 'Logs', 'Nginx', 'SSH', 'Processes', 'System'];

mkdirSync(options.output, { recursive: true });
const pageDriverSource = readFileSync(join(scriptDirectory, 'page_driver.js'), 'utf8');
const devTools = await DevTools.connect(options.port);

const page = async (functionName, ...parameters) => {
    const loaded = await devTools.evaluate('typeof globalThis.screenshotDriver === "object"');
    if (!loaded)
        await devTools.evaluate(pageDriverSource);
    return devTools.call('screenshotDriver', functionName, ...parameters);
};

const log = (message) => console.log(`[drive] ${message}`);

const capture = async (name) => {
    await page('prepareCapture');
    const path = join(options.output, `${name}.png`);
    await devTools.screenshot(path);
    log(`captured ${path}`);
};

let sshTerminalPrepared = false;

/**
 * @brief Opens (or selects) the SSH session and types a few commands once, so terminal and history have content.
 */
const ensureSshSession = async () => {
    await page('openSession', serverName, layoutName, sshTabTitle, true);
    if (sshTerminalPrepared)
        return;
    await page('clearTerminal', 'terminal');
    await page('typeCommand', 'terminal', `cd ${remoteRootFromHome}/website`);
    await page('typeCommand', 'terminal', 'ls -la');
    await page('typeCommand', 'terminal', 'tail -n 5 ../logs/access.log | cut -c1-84');
    sshTerminalPrepared = true;
};

const showProject = async () => {
    await page('activatePanel', 'file-explorer');
    await page('activatePanel', 'terminal');
    await page('navigate', 0, `${home}/Projects/website`, 'index.html');
    await page('navigate', 1, `${remoteRoot}/website`, 'index.html');
};

let releasesDownloaded = false;

const downloadReleases = async () => {
    if (releasesDownloaded)
        return;
    await page('activatePanel', 'file-explorer');
    await page('activatePanel', 'operation-queue');
    await page('navigate', 0, `${home}/Downloads`);
    await page('navigate', 1, `${remoteRoot}/releases`, 'website-1.4.1.tar.gz');
    await page('select', 1, 'website-1.4.0.tar.gz');
    await page('select', 1, 'website-1.4.1.tar.gz', true);
    await page('contextAction', 1, 'website-1.4.1.tar.gz', 'Download', true);
    await page('waitQueueDone');
    releasesDownloaded = true;
};

const scenes = {
    session: async () => {
        await ensureSshSession();
        await downloadReleases();
        await page('activatePanel', 'operation-queue');
        await showProject();
        await capture('session');
    },

    transfers: async () => {
        await ensureSshSession();
        await page('activatePanel', 'file-explorer');
        await page('activatePanel', 'operation-queue');
        await page('navigate', 0, `${home}/Videos`);
        await page('navigate', 1, `${remoteRoot}/media`, 'conference-day-4.mp4');
        const operationsBefore = await page('operationCount');
        for (const day of [1, 2, 3, 4]) {
            const name = `conference-day-${day}.mp4`;
            await page('select', 1, name);
            await page('contextAction', 1, name, 'Download', true);
        }
        try {
            log(`downloading: ${await page('waitAllProgress', 20, operationsBefore)}`);
            await capture('transfers');
        } finally {
            await page('cancelOperations');
        }
    },

    server_copy: async () => {
        await ensureSshSession();
        await downloadReleases();
        await page('activatePanel', 'file-explorer');
        await page('activatePanel', 'operation-queue');
        await page('navigate', 1, `${remoteRoot}/backups`);
        const secondRemote = await page('showOrigin', 0, 'Remote');
        try {
            await page('navigate', secondRemote, remoteRoot, 'media');
            await page('select', secondRemote, 'media');
            const operationsBefore = await page('operationCount');
            await page('contextAction', secondRemote, 'media', 'Copy to Other Side');
            log(`copied: ${await page('waitProgress', 20, operationsBefore)}`);
            await capture('server_copy');
            await page('waitQueueDone');
        } finally {
            await page('showOrigin', secondRemote, 'Local');
        }
    },

    history: async () => {
        await ensureSshSession();
        await page('activatePanel', 'command-history');
        await page('waitPanelText', 'command-history', ['docker compose ps']);
        await capture('history');
    },

    snippets: async () => {
        await ensureSshSession();
        await page('activatePanel', 'command-snippets');
        await page('addPresetFolders', presetFolders);
        await page('selectSnippetFolder', 'Git');
        await capture('snippets');
    },

    snippet_variables: async () => {
        await ensureSshSession();
        await page('activatePanel', 'command-snippets');
        await page('addPresetFolders', ['Git']);
        await page('selectSnippetFolder', 'Git');
        await page('fillSnippet', 'Create branch', { branch: 'feature/contact-form' });
        try {
            await capture('snippet_variables');
        } finally {
            await page('closeSnippetForm');
        }
    },

    synchronize: async () => {
        await ensureSshSession();
        await page('activatePanel', 'file-explorer');
        await page('navigate', 0, `${home}/Projects`, 'website');
        await page('select', 0, 'website');
        await page('navigate', 1, remoteRoot, 'website');
        await page('contextAction', 1, 'website', 'Synchronize...');
        log(`sync result: ${await page('waitSyncResult')}`);
        await capture('synchronize');
        for (const [name, direction] of [['synchronize_upload', 'Upload only'], ['synchronize_download', 'Download only']]) {
            await page('setSyncDirection', direction, true);
            log(`${direction}: ${await page('waitSyncResult')}`);
            await capture(name);
        }
        await page('closeSyncDialog');
    },

    download_as_archive: async () => {
        await ensureSshSession();
        await page('activatePanel', 'file-explorer');
        await page('navigate', 0, `${home}/Downloads`);
        await page('navigate', 1, remoteRoot, 'website');
        await page('contextAction', 1, 'website', 'Download as Archive');
        await page('waitArchiveDialog');
        await capture('download_as_archive');
        for (const extension of ['.tar', '.tar.bz2', '.tar.zst', '.tar.xz']) {
            log(`the dialog with ${extension} is at ${await page('setArchiveFormat', extension)}`);
            await capture(`download_as_archive${extension.replaceAll('.', '_')}`);
        }
        await page('cancelArchiveDialog');
    },

    editor: async () => {
        const name = 'index.html';
        await ensureSshSession();
        await downloadReleases();
        await page('activatePanel', 'operation-queue');
        await showProject();
        await page('select', 1, name);
        await page('contextAction', 1, name, 'Open in Editor');
        try {
            await page('waitDocument', name);
            await capture('editor');
        } finally {
            await page('closeDocument', name);
        }
    },

    // A file from an old export: Latin-1 bytes and two kinds of line endings.
    editor_modes: async () => {
        const name = 'customers.csv';
        await ensureSshSession();
        await page('activatePanel', 'file-explorer');
        await page('navigate', 1, `${remoteRoot}/imports`, name);
        await page('select', 1, name);
        await page('contextAction', 1, name, 'Open in Editor');
        try {
            await page('showDocumentMode', name, 'Raw text');
            await capture('editor_raw');
            await page('showDocumentMode', name, 'Hex');
            await capture('editor_hex');
        } finally {
            await page('closeDocument', name);
        }
    },

    two_local: async () => {
        await ensureSshSession();
        await downloadReleases();
        await page('activatePanel', 'operation-queue');
        await showProject();
        const secondLocal = await page('showOrigin', 1, 'Local');
        try {
            await page('navigate', 0, `${home}/Downloads`, 'invoice-2026-12.pdf');
            await page('navigate', secondLocal, `${home}/Documents/invoices`, 'invoice-2026-11.pdf');
            await page('select', 0, 'invoice-2026-12.pdf');
            await capture('two_local');
        } finally {
            await page('showOrigin', secondLocal, 'Remote');
        }
    },

    live_edit: async () => {
        const drafts = ['release-notes.md', 'roadmap.md'];
        await ensureSshSession();
        await page('activatePanel', 'file-explorer');
        await page('activatePanel', 'file-tracking');
        await page('navigate', 0, `${home}/Documents/drafts`, drafts[0]);
        await page('navigate', 1, `${remoteRoot}/docs`);
        for (const draft of drafts)
            await page('contextAction', 0, draft, 'Upload and Watch', true);
        await page('waitPanelText', 'file-tracking', drafts);
        await page('navigate', 1, `${remoteRoot}/docs`, drafts[drafts.length - 1]);
        await capture('live_edit');
    },

    theming: async () => {
        await ensureSshSession();
        await downloadReleases();
        await page('activatePanel', 'operation-queue');
        await showProject();
        await page('setColorMode', 'light');
        try {
            await capture('theming');
        } finally {
            await page('setColorMode', options.mode);
        }
    },

    settings: async () => {
        await page('openSettings');
        try {
            await page('selectSettingsSection', serverName);
            await page('searchSettings', 'timeout', 1);
            await capture('settings');
        } finally {
            await page('closeSettings');
        }
    },

    local: async () => {
        await page('openSession', shellName, layoutName, shellName, false);
        await page('clearTerminal', 'terminal');
        await page('typeCommand', 'terminal', 'cd ~/Projects/api-server');
        await page('typeCommand', 'terminal', 'git log --oneline --graph --decorate -12');
        await page('typeCommand', 'terminal', 'ls -F --color=auto');
        await page('navigate', 0, `${home}/Projects/api-server`, 'README.md');
        await capture('local');
    },

    // Needs --server-name: staging.example.com is the same server then, under a name with no known key.
    host_key: async () => {
        await ensureSshSession();
        await showProject();
        await page('startSession', 'staging', layoutName);
        await page('waitHostKeyDialog');
        try {
            await page('selectSessionTab', sshTabTitle);
            await capture('host_key');
        } finally {
            await page('refuseHostKey');
        }
    },

    // Last, its session stays open as a tab.
    ftp: async () => {
        if (!(await page('selectSessionTab', ftpTabTitle))) {
            await page('startSession', ftpName, layoutName);
            await page('waitCertificateDialog');
            await page('answerCertificateDialog', 'yes');
            await page('waitSession', ftpTabTitle, false, true);
            await page('navigate', 0, `${home}/Downloads`, 'team-photo.jpg');
            await page('navigate', 1, '/pub', 'readme.txt');
            await page('select', 1, 'large_file.bin');
            await page('select', 1, 'readme.txt', true);
            await page('contextAction', 1, 'readme.txt', 'Download', true);
            await page('waitQueueDone');
            await page('navigate', 0, `${home}/Downloads`, 'readme.txt');
        }
        // Trusted once holds for a server until the app ends, so the dialog is the one of the second server. Its own
        // tab is empty until the answer, so the connected session is shown behind it.
        await page('startSession', ftpsName, layoutName);
        await page('waitCertificateDialog');
        try {
            await page('selectSessionTab', ftpTabTitle);
            await page(
                'hideCertificateHostName',
                options['server-name'] || ftpsName,
                options['remote-host'],
                options['server-name'] || options['remote-host']
            );
            await capture('ftp');
        } finally {
            await page('answerCertificateDialog', 'cancel');
        }
    },
};

const requested = options.scenes ? options.scenes.split(',').map((each) => each.trim()).filter(Boolean) : Object.keys(scenes).filter((name) => name !== 'host_key' || options['server-name']);
const unknown = requested.filter((name) => !scenes[name]);
if (unknown.length > 0) {
    console.error(`unknown scenes: ${unknown.join(', ')}; known: ${Object.keys(scenes).join(', ')}`);
    process.exit(2);
}

await devTools.send('Emulation.setDeviceMetricsOverride', {
    width: Number(options.width),
    height: Number(options.height),
    deviceScaleFactor: Number(options.scale),
    mobile: false,
});
log(`viewport ${JSON.stringify(await page('viewport'))}`);
await page('assertNoDialog');

const failures = [];
for (const name of requested) {
    log(`scene ${name}`);
    try {
        await scenes[name]();
    } catch (error) {
        failures.push(name);
        console.error(`[drive] scene ${name} failed: ${error.message}`);
        await devTools.screenshot(join(options.output, `${name}.failed.png`)).catch(() => {});
        const left = await page('resetUi').catch((resetError) => resetError.message);
        if (left)
            console.error(`[drive] still open after the reset: ${left}`);
    }
}
devTools.close();
if (failures.length > 0) {
    console.error(`[drive] failed scenes: ${failures.join(', ')} (see the .failed.png captures)`);
    process.exit(1);
}
