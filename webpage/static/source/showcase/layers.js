// The app window pulled apart into glass slabs: a file travels between the two file columns.

const strokes = {
    close: 'M6 6l12 12M18 6L6 18',
    chevron: 'M6 9l6 6 6-6',
    connect: 'M4 5l8 7-8 7zM12 5l8 7-8 7z',
    plus: 'M12 4v16M4 12h16',
    save: 'M5 4h11l3 3v13H5zM8 4v5h7V4M8 20v-6h8v6',
    sun: 'M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8zM12 2v2M12 20v2M2 12h2M20 12h2M5 5l1.4 1.4M17.6 17.6L19 19M5 19l1.4-1.4M17.6 6.4L19 5',
    bell: 'M6 17V11a6 6 0 0 1 12 0v6l1.5 1.5h-15zM10 21h4',
    pen: 'M4 20l1-4L16 5l3 3L8 19zM14 20h6',
    settings: 'M4 7h9M19 7h1M4 17h1M11 17h9M16 4.5a2.5 2.5 0 1 0 0 5 2.5 2.5 0 0 0 0-5zM8 14.5a2.5 2.5 0 1 0 0 5 2.5 2.5 0 0 0 0-5z',
    search: 'M10.5 4a6.5 6.5 0 1 0 0 13 6.5 6.5 0 0 0 0-13zM15.5 15.5L20 20',
    laptop: 'M6 6h12v10H6zM3 19h18',
    server: 'M7 3h10v18H7zM10 7h4M10 10.5h4M10 14h4M12 17.5v.2',
    download: 'M12 4v11M7 11l5 5 5-5M5 20h14',
    upload: 'M12 16V5M7 9l5-5 5 5M5 20h14',
    document: 'M6 3h8l4 4v14H6zM14 3v4h4M9 12h6M9 16h6',
    refresh: 'M19 12a7 7 0 1 1-2-5M19 4v4h-4',
    arrow: 'M4 12h15M14 7l5 5-5 5',
    pause: 'M8 5v14M16 5v14',
    play: 'M7 5l12 7-12 7z',
    sides: 'M4 5h16v14H4zM10 5v14',
    together: 'M12 3l9 5-9 5-9-5zM3 12.5l9 5 9-5',
    apart: 'M12 2.5l8 4.4-8 4.4-8-4.4zM4 12l8 4.4 8-4.4M4 17l8 4.4 8-4.4',
};

const shapes = {
    folder:
        '<path class="sc-layers__folder-back" d="M4 12a4 4 0 0 1 4-4h10c5 0 5 5 10 5h12a4 4 0 0 1 4 4v19a4 4 0 0 1-4 4H8a4 4 0 0 1-4-4z"/><path class="sc-layers__folder-front" d="M8 23a4 4 0 0 1 4-4h6c5 0 5-4 10-4h14a4 4 0 0 1 4 4v17a4 4 0 0 1-4 4H8z"/>',
    file: '<path fill="currentColor" fill-rule="evenodd" d="M10 8a5 5 0 0 1 5-5h12l12 12v25a5 5 0 0 1-5 5H15a5 5 0 0 1-5-5zM26 7v6a3 3 0 0 0 3 3h6zM17.5 24a2 2 0 0 0 0 4h14a2 2 0 0 0 0-4zM17.5 32a2 2 0 0 0 0 4h14a2 2 0 0 0 0-4z"/>',
    page: '<path fill="currentColor" fill-rule="evenodd" d="M6 3h36l-3.2 36L24 44 9.2 39zM13.5 10.5l1.4 15.5h16.5l-.6 6.3-6.8 2-6.8-2-.3-3.8h-4.4l.6 7.3L24 39l10.9-3.2L36.3 21.5H19.1l-.5-6.4h18.3l.4-4.6z"/>',
};

const icon = (name, size = 18) =>
    `<svg class="sc-layers__icon" width="${size}" height="${size}" viewBox="0 0 24 24"><path d="${strokes[name]}"/></svg>`;
const shape = (name, size) => `<svg width="${size}" height="${size}" viewBox="0 0 48 48">${shapes[name]}</svg>`;

const logo =
    '<svg width="22" height="22" viewBox="110 110 280 280"><path fill="currentColor" transform="matrix(1.4755152,0,0,1.4755152,-118.95322,-118.94235)" d="m364.3 293.5-.3.4-26.6 31.8-22.6 26.8-22.6-26.8-26.6-31.8-.3-.4h29v-28.2h.1l.2-31.8c-.1-3.2-.2-6.4-.5-9.7-1.8-26-24.3-39.5-47.2-37.1-25 2.5-39.7 20.2-41 46.3v4.6L202 233l-9.1-10.6-.6-.6-7.3-8.7-11.4 13.5-9.1 10.8v-89.9h41.3v24.1c13.5-17.2 33.5-24.3 55.6-24.1 46.7.4 73 36.3 73.3 80.9v4.6l.1 7.5v24.8l.3 28.2h29zM164.7 292h-29l.3-.4 26.6-31.8 22.5-26.8 22.6 26.8 26.5 31.8.3.4h-29l-.1 28.1-.2 32.4-20.1-.2-20.1.2-.1-32.4z"/></svg>';

const button = (content, modifier = '') => `<span class="sc-layers__control ${modifier}">${content}</span>`;
const split = label => button(`<b>${label}</b><i>${icon('chevron', 15)}</i>`, 'sc-layers__control--split');
const tab = (label, active) =>
    `<span class="sc-layers__tab ${active ? 'is-active' : ''}">${label}${icon('close', 13)}</span>`;
const tabs = content =>
    `<div class="sc-layers__tabs">${content}<span class="sc-layers__tab sc-layers__tab--add">${icon('plus', 13)}</span></div>`;

const toolbarParts = {
    server: () => button(`<em>Server</em><b>demo-server</b>${icon('chevron', 16)}`, 'sc-layers__control--select'),
    connect: () => button(`${icon('connect')}<b>Connect</b>`, 'is-accent'),
    end: () => button(`${icon('close', 16)}<b>End Session</b>`),
    add: () => button(`${icon('plus')}<b>Add Server</b>`, 'sc-layers__control--plain'),
    layout: () => button(`<em>Layout</em><b>Workspace</b>${icon('chevron', 16)}`, 'sc-layers__control--select'),
    rule: () => '<span class="sc-layers__rule"></span>',
    space: () => '<span class="sc-layers__space"></span>',
    icons: () => ['sun', 'bell', 'pen', 'settings'].map(name => button(icon(name), 'sc-layers__control--square')).join(''),
};
const toolbarMarkup = ({ compact, toolbar }) => `
    <div class="sc-layers__toolbar">
        ${button(logo, 'sc-layers__control--square is-accent')}
        ${toolbar.map(part => toolbarParts[part]()).join('')}
    </div>
    ${compact ? '' : '<div class="sc-layers__sessions"><span class="sc-layers__session">demo@example.com:22</span></div>'}`;

const terminalMarkup = () => `
    ${tabs(tab('Terminal', true))}
    <div class="sc-layers__terminal-bar">${icon('save', 16)}${icon('document', 16)}</div>
    <pre class="sc-layers__terminal"></pre>`;

const rowMarkup = compact => `
    <div class="sc-layers__row">
        <span class="sc-layers__row-icon"></span>
        <span class="sc-layers__row-path"><span data-field="from"></span>${icon('arrow', 14)}<span data-field="into"></span></span>
        <span class="sc-layers__row-count"><span data-field="speed"></span></span>
        <span class="sc-layers__bar"><span class="sc-layers__bar-fill"></span><span class="sc-layers__bar-text"></span></span>
    </div>`;

const queueMarkup = compact => `
    ${tabs(tab('Operation Queue', true) + tab('File Tracking'))}
    ${
        compact
            ? ''
            : `<div class="sc-layers__queue-tools">
        ${button(`${icon('pause', 16)}<b>Pause</b>`)}${split('Cancel All')}${split('Limit off')}
    </div>
    <div class="sc-layers__queue-tabs"><span class="is-active">Queue</span><span>Priority</span><span>Failed<i>0</i></span></div>`
    }
    ${rowMarkup(compact)}
    ${compact ? '' : '<div class="sc-layers__queue-foot"><span class="sc-layers__switch"></span>Auto Remove Completed Operations</div>'}`;

const tileMarkup = ({ name, kind, slot, landed }, grid) => {
    const [left, top] = slotPosition(slot, grid);
    return `<div class="sc-layers__tile ${landed ? 'is-away' : ''}" data-file="${name}" style="left:${left}px;top:${top}px;width:${grid.tile[0]}px;height:${grid.tile[1]}px">${tileContent(name, kind, grid)}</div>`;
};
const tileContent = (name, kind, grid) => `${shape(kind, grid.symbol)}<span>${name}</span>`;

const columnMarkup = (side, { files, path }, { grid, compact }) => {
    const sideIcon = side === 'local' ? 'laptop' : 'server';
    const label = side === 'local' ? 'LOCAL' : 'REMOTE';
    const head = `
    ${tabs(side === 'local' ? tab('File Explorer', true) : '')}
    <div class="sc-layers__column-tools">
        ${split('New')}${split('Sort')}${split('View')}
        <span class="sc-layers__space"></span>${button(icon('sides'), 'sc-layers__control--square')}
    </div>
    <div class="sc-layers__search">${icon('search', 22)}<span>Search</span></div>`;
    return `
    ${compact ? '' : head}
    <div class="sc-layers__wallpaper" style="top:${grid.top}px">${files.map(file => tileMarkup(file, grid)).join('')}</div>
    <div class="sc-layers__path">
        ${button(icon('refresh'), 'sc-layers__control--square')}
        <span class="sc-layers__location"><strong>${icon(sideIcon, 15)}${label}${icon('chevron', 14)}</strong><span>${path}</span></span>
    </div>`;
};

const slotPosition = (slot, grid) => [
    grid.padding + (slot % grid.columns) * (grid.tile[0] + grid.gap),
    grid.padding + Math.floor(slot / grid.columns) * (grid.tile[1] + grid.gap),
];

const listFiles = entries =>
    entries.map(([name, slot, kind = 'folder', landed = false]) => ({ name, slot, kind, landed }));

const localPath = '/home/demo/website';
const remotePath = '/var/www/website';

const transfers = [
    { name: 'photos.zip', from: 'local', into: 'remote', size: 86.4, unit: 'MB', listed: '87M' },
    { name: 'dump.sql', from: 'remote', into: 'local', size: 212, unit: 'MB', listed: '212M' },
    { name: 'tour.mp4', from: 'local', into: 'remote', size: 202.6, unit: 'MB', listed: '203M' },
];

const localFiles = listFiles([
    ['..', 0],
    ['blog', 1],
    ['css', 2],
    ['images', 3],
    ['about.html', 4, 'page'],
    ['index.html', 5, 'page'],
    ['photos.zip', 6, 'file'],
    ['robots.txt', 7, 'file'],
    ['tour.mp4', 8, 'file'],
    ['dump.sql', 9, 'file', true],
]);
const remoteFiles = listFiles([
    ['..', 0],
    ['backups', 1],
    ['blog', 2],
    ['css', 3],
    ['images', 4],
    ['about.html', 5, 'page'],
    ['index.html', 6, 'page'],
    ['robots.txt', 7, 'file'],
    ['dump.sql', 8, 'file'],
    ['photos.zip', 9, 'file', true],
    ['tour.mp4', 10, 'file', true],
]);

const fewLocalFiles = listFiles([
    ['blog', 0],
    ['css', 1],
    ['images', 2],
    ['index.html', 3, 'page'],
    ['photos.zip', 4, 'file'],
    ['tour.mp4', 5, 'file'],
    ['dump.sql', 6, 'file', true],
]);
const fewRemoteFiles = listFiles([
    ['backups', 0],
    ['blog', 1],
    ['css', 2],
    ['index.html', 3, 'page'],
    ['dump.sql', 4, 'file'],
    ['photos.zip', 5, 'file', true],
    ['tour.mp4', 6, 'file', true],
]);

// Every length is in pixels of the window at scale 1. camera is the pitch and turn while the window is apart,
// distance how far away the eye is, scales the smallest and largest scale of the pulled slabs.
// For a slab, rect is the place in the window, apart how far it is pulled from there, reach how far it comes
// to the front, hidden how much of it may lie below the first screen.
const wideLayout = {
    compact: false,
    size: [1108, 700],
    camera: [42.5, -23],
    distance: 3333,
    scales: [0.6, 1.08],
    plate: 34,
    plateSpread: 0.95,
    thickness: 18,
    frame: 10,
    rise: 190,
    terminalRows: 10,
    slabs: {
        terminal: { rect: [0, 96, 440, 320], apart: [-16, -12, 76], reach: 200 },
        queue: { rect: [0, 420, 440, 280], apart: [-22, 30, 190], reach: 110, hidden: 110 },
        local: { rect: [444, 96, 330, 604], apart: [0, 0, 120], reach: 110 },
        remote: { rect: [778, 96, 330, 604], apart: [-6, -122, 210], reach: 110 },
        toolbar: { rect: [0, 0, 1108, 92], apart: [276, -152, 240] },
    },
    toolbar: ['server', 'connect', 'end', 'rule', 'add', 'rule', 'layout', 'space', 'icons'],
    grid: { tile: [97, 94], gap: 8, padding: 11, columns: 3, symbol: 46, top: 128 },
    local: localFiles,
    remote: remoteFiles,
};

const squareLayout = {
    compact: false,
    size: [830, 744],
    camera: [42.5, -22],
    distance: 3333,
    scales: [0.6, 1.05],
    plate: 34,
    plateSpread: 0.94,
    thickness: 18,
    frame: 10,
    rise: 170,
    terminalRows: 8,
    slabs: {
        terminal: { rect: [0, 488, 420, 256], apart: [2, -12, 60], reach: 200, hidden: 200 },
        queue: { rect: [424, 488, 406, 256], apart: [-38, 6, 225], reach: 110, hidden: 90 },
        local: { rect: [0, 96, 413, 388], apart: [-12, 4, 122], reach: 110 },
        remote: { rect: [417, 96, 413, 388], apart: [0, -8, 240], reach: 110 },
        toolbar: { rect: [0, 0, 830, 92], apart: [330, -48, 263] },
    },
    toolbar: ['server', 'connect', 'rule', 'layout', 'space', 'icons'],
    grid: { tile: [92, 92], gap: 8, padding: 10, columns: 4, symbol: 46, top: 128 },
    local: fewLocalFiles,
    remote: fewRemoteFiles,
};

const narrowLayout = {
    compact: true,
    size: [372, 643],
    camera: [40, -14],
    distance: 2600,
    // Always as wide as the page. A phone scrolls anyway.
    scales: [2, 2],
    plate: 20,
    plateSpread: 0.84,
    thickness: 12,
    frame: 7,
    rise: 110,
    slabs: {
        toolbar: { rect: [0, 0, 372, 54], apart: [44, -10, 138] },
        local: { rect: [0, 57, 372, 238], apart: [30, -2, 96], reach: 50 },
        remote: { rect: [0, 298, 372, 238], apart: [-26, 10, 80], reach: 50 },
        queue: { rect: [0, 539, 372, 104], apart: [-70, 36, 66], reach: 50 },
    },
    toolbar: ['server', 'connect'],
    grid: { tile: [80, 82], gap: 8, padding: 10, columns: 4, symbol: 40, top: 0 },
    local: fewLocalFiles,
    remote: fewRemoteFiles,
};

// The style sheet has the same limit for phones.
const layoutFor = width => {
    if (width <= 720) return narrowLayout;
    return width <= 1200 ? squareLayout : wideLayout;
};

const partNames = {
    terminal: 'Terminal',
    queue: 'Operation queue',
    local: 'Local files',
    remote: 'Remote files',
};

const clamp = (value, low = 0, high = 1) => Math.min(high, Math.max(low, value));
const mix = (start, end, amount) => start + (end - start) * amount;
const mixAll = (start, end, amounts) => start.map((value, index) => mix(value, end[index], amounts[index]));
const smooth = value => value * value * (3 - 2 * value);
// The smaller of both. Near the limit the value slows down instead of stopping at once.
const atMost = (value, limit, softness) => {
    const closeness = Math.max(0, softness - Math.abs(value - limit));
    return Math.min(value, limit) - (closeness ? (closeness * closeness) / (4 * softness) : 0);
};
const atLeast = (value, limit, softness) => -atMost(-value, -limit, softness);
const easeOut = value => 1 - Math.pow(1 - value, 4);
const span = (time, start, end) => clamp((time - start) / (end - start));

// Constant speed with a soft start and stop, like a real transfer.
const travel = value => {
    const ramp = 0.22;
    const speed = 1 / (1 - ramp);
    if (value < ramp) return (speed * value * value) / (2 * ramp);
    if (value > 1 - ramp) return 1 - (speed * (1 - value) * (1 - value)) / (2 * ramp);
    return speed * (value - ramp / 2);
};

// A critically damped spring. It can be turned round at any moment without a jump.
const follow = (spring, goal, elapsed, response) => {
    if (spring.value === goal && !spring.speed) return false;
    const stiffness = (2 * Math.PI) / response;
    const offset = spring.value - goal;
    const pull = spring.speed + stiffness * offset;
    const decay = Math.exp(-stiffness * elapsed);
    spring.value = goal + (offset + pull * elapsed) * decay;
    spring.speed = (spring.speed - stiffness * pull * elapsed) * decay;
    if (Math.abs(spring.value - goal) < 0.0008 && Math.abs(spring.speed) < 0.01) Object.assign(spring, { value: goal, speed: 0 });
    return true;
};

const turned = ([first, second], degrees) => {
    const angle = (degrees * Math.PI) / 180;
    return [first * Math.cos(angle) - second * Math.sin(angle), first * Math.sin(angle) + second * Math.cos(angle)];
};
const toView = ([left, top, height], pitch, turn) => {
    const [across, along] = turned([left, top], turn);
    return [across, ...turned([along, height], pitch)];
};
const fromView = ([across, down, near], pitch, turn) => {
    const [along, height] = turned([down, near], -pitch);
    return [...turned([across, along], -turn), height];
};

const fromMiddle = ({ size }, [left, top, height]) => [left - size[0] / 2, top - size[1] / 2, height];

// The way from a slab to the eye. Along it a slab grows in place instead of leaving the pointer.
const sightOf = (layout, { rect, apart }) => {
    const [pitch, turn] = layout.camera;
    const middle = [rect[0] + apart[0] + rect[2] / 2, rect[1] + apart[1] + rect[3] / 2, apart[2]];
    const [across, down, near] = toView(fromMiddle(layout, middle), pitch, turn);
    const way = [-across, -down, layout.distance - near];
    const length = Math.hypot(...way);
    return fromView(
        way.map(value => value / length),
        pitch,
        turn,
    );
};

// The corners of a front and a back face as the eye sees them, from the middle of the window and at scale 1.
const facesOf = (layout, [left, top, height], [width, length], { frame, depth }, pitch, turn) =>
    [height, height - depth].map(level =>
        [
            [left - frame, top - frame],
            [left + width + frame, top - frame],
            [left + width + frame, top + length + frame],
            [left - frame, top + length + frame],
        ].map(corner => {
            const [across, down, near] = toView(fromMiddle(layout, [...corner, level]), pitch, turn);
            const nearness = layout.distance / (layout.distance - near);
            return [across * nearness, down * nearness];
        }),
    );
const plateFaces = (layout, spread, pitch, turn) => {
    const [width, length] = layout.size;
    const start = [(width * (1 - spread)) / 2, (length * (1 - spread)) / 2, 0];
    return facesOf(layout, start, [width * spread, length * spread], { frame: 0, depth: layout.plate }, pitch, turn);
};
const slabFaces = (layout, place, { rect }, pitch, turn, frame = layout.frame) =>
    facesOf(layout, place, [rect[2], rect[3]], { frame, depth: layout.thickness }, pitch, turn);

const extentOf = faces => {
    const values = axis => faces.flat().map(corner => corner[axis]);
    return { left: Math.min(...values(0)), right: Math.max(...values(0)), top: Math.min(...values(1)), bottom: Math.max(...values(1)) };
};

// The pulled slabs, each where it hangs and where it is once it came to the front.
const pulledFaces = layout => {
    const slabs = Object.values(layout.slabs).map(slab => {
        const { rect, apart, reach = 0, hidden = 0 } = slab;
        const sight = sightOf(layout, slab);
        const hangs = [rect[0] + apart[0], rect[1] + apart[1], apart[2]];
        const raised = hangs.map((value, axis) => value + sight[axis] * reach);
        const [hanging, inFront] = [hangs, raised].map(place => slabFaces(layout, place, slab, ...layout.camera));
        return { faces: [...hanging, ...inFront], lowest: extentOf(hanging).bottom - hidden };
    });
    return {
        faces: [...plateFaces(layout, layout.plateSpread, ...layout.camera), ...slabs.flatMap(slab => slab.faces)],
        lowest: Math.max(...slabs.map(slab => slab.lowest)),
    };
};

// Where the outline of a face runs between two verticals.
const heightsBetween = (face, left, right) =>
    face.flatMap((corner, index) => {
        const next = face[(index + 1) % face.length];
        const crossings = [left, right]
            .filter(vertical => (corner[0] - vertical) * (next[0] - vertical) < 0)
            .map(vertical => mix(corner[1], next[1], (vertical - corner[0]) / (next[0] - corner[0])));
        return corner[0] >= left && corner[0] <= right ? [corner[1], ...crossings] : crossings;
    });
// The same for a moving face. A corner beside the verticals counts less with every pixel, so that nothing jumps
// when a face moves past them.
const heightsNear = (face, left, right) => [
    ...heightsBetween(face, left, right),
    ...face.map(([across, down]) => down + 1.5 * Math.max(left - across, across - right, 0)),
];
const covers = (faces, [across, down, scale], { left, right, top, bottom }) =>
    faces.some(face => {
        const heights = heightsBetween(face, (left - across) / scale, (right - across) / scale);
        return Math.min(...heights) * scale + down < bottom && Math.max(...heights) * scale + down > top;
    });

const wordGap = 22;

// How far down the slabs have to go to stay below every word that they would cross.
const belowWords = (faces, { words, ceiling }, across, scale, heightsOf = heightsBetween) => {
    const needed = words.flatMap(({ left, right, bottom }) => {
        const [start, end] = [left - wordGap, right + wordGap].map(vertical => (vertical - across) / scale);
        return faces.map(face => bottom + wordGap - scale * Math.min(...heightsOf(face, start, end)));
    });
    return Math.max(ceiling - scale * extentOf(faces).top, ...needed.filter(Number.isFinite));
};

// The largest scale at which the slabs fit between the edges of the page, clear of the words and on the first screen.
const placePulled = (layout, pulled, room) => {
    const outer = extentOf(pulled.faces);
    const [least, most] = layout.scales;
    const widest = (room.right - room.left) / (outer.right - outer.left);
    const placeAt = (scale, across = room.right - outer.right * scale) => [across, belowWords(pulled.faces, room, across, scale), scale];
    const fits = ([, down, scale]) => down + pulled.lowest * scale <= room.bottom;
    let scale = Math.min(most, widest);
    if (!fits(placeAt(scale))) {
        let small = Math.min(least, scale);
        for (let step = 0; step < 9; step++) {
            const between = (small + scale) / 2;
            if (fits(placeAt(between))) small = between;
            else scale = between;
        }
        scale = small;
    }
    const place = placeAt(scale);
    // A large screen has room to spare, so the slabs move towards the words.
    while (place[0] + outer.right * scale > room.pageRight) {
        const closer = placeAt(scale, place[0] - 8);
        if (closer[1] > place[1] + 1) break;
        place.splice(0, 3, ...closer);
    }
    return [...place, ...layout.camera];
};

const controlsSize = [216, 44];
const controlsGap = 20;
const navigationGap = 12;
// The bar that stays at the top of the window, with the air below it.
const navigationSpace = 90;
// How much of a screen the page is scrolled while the window rests below the bar.
const restShare = 0.5;
// Between the words and the window once it is together.
const windowGap = 40;

// A pose is the window's middle (left, top), its scale and the pitch and turn of the camera.
const posesFor = (layout, room) => {
    const [windowWidth, windowHeight] = layout.size;
    const { height, top, page, pageLeft, middle, wordsEnd, wordsSide, calm } = room;
    const flat = (left, above, scale) => [left, above + (windowHeight * scale) / 2, scale, 0, 0];
    const pulled = pulledFaces(layout);
    const outer = extentOf(pulled.faces);
    const open = placePulled(layout, pulled, room);
    const scale = open[2];
    const belowWindow = controlsGap + controlsSize[1] + 16;
    const screen = height - top;
    const pageScale = page / windowWidth;
    const screenScale = (screen - navigationGap - belowWindow) / windowHeight;
    const wholeScale = clamp(screenScale, (layout.compact ? 0.85 : 0.6) * pageScale, pageScale);
    const wholeBelow = flat(middle, wordsEnd + windowGap, wholeScale);
    const besideScale = Math.min((room.right - wordsSide - 28) / windowWidth, (screen - 48) / windowHeight, pageScale);
    const beside = flat(room.right - (windowWidth * besideScale) / 2, (screen - windowHeight * besideScale) / 2, besideScale);
    const whole = besideScale > 0.55 ? beside : wholeBelow;

    const openEnd = pose => pose[1] + outer.bottom * pose[2];
    const wholeEnd = pose => pose[1] + (windowHeight * pose[2]) / 2;
    const controlsFit = (pose, [left, place]) =>
        !covers(pulled.faces, pose, { left, right: left + controlsSize[0], top: place - 12, bottom: place + controlsSize[1] });
    const windowLeft = middle - (windowWidth * wholeBelow[2]) / 2;
    const underWindow = [windowLeft, wholeEnd(wholeBelow) + controlsGap];

    // Below the words the pulled slabs hang in the middle, or as far to the right as the controls under the window need.
    const openBelowAt = across => [across, belowWords(pulled.faces, room, across, scale, heightsNear), scale, ...layout.camera];
    let openBelow = openBelowAt(middle - ((outer.left + outer.right) / 2) * scale);
    while (!controlsFit(openBelow, underWindow) && openBelow[0] + outer.right * scale < room.right - 8) {
        openBelow = openBelowAt(openBelow[0] + 8);
    }

    // The controls stand at the end of the first screen if there is room, or else below everything.
    const firstScreen = screen - 42 - controlsSize[1];
    const besideWindow = whole === beside || wholeEnd(whole) + controlsGap < firstScreen;
    const inView = !layout.compact && besideWindow && firstScreen > wordsEnd + controlsGap && controlsFit(open, [pageLeft, firstScreen]);
    const last = Math.max(openEnd(open), calm ? wholeEnd(whole) : Math.max(openEnd(openBelow), wholeEnd(wholeBelow)));
    const fitsUnder = inView && !calm && controlsFit(openBelow, underWindow);
    const lowControls = [calm ? pageLeft : windowLeft, fitsUnder ? underWindow[1] : last + controlsGap];

    // The window is together when it has its place right below the bar, or earlier if all of it is in view by then.
    const atBar = wordsEnd + windowGap - navigationGap;
    const scroll = layout.compact
        ? [Math.min(atBar - 200, top + open[1] - height / 2 + 40), atBar]
        : [30, Math.min(atBar, Math.max(330, top + wholeEnd(wholeBelow) + belowWindow - height))];
    return {
        words: room.words,
        open,
        whole,
        openBelow,
        wholeBelow,
        scroll,
        limits: whole === beside ? [open[0] + outer.left * scale, wordsSide + wordGap] : [room.left, room.left],
        // The style sheet puts the controls at the left edge of the page, or in the middle on a phone.
        controls: [inView ? [pageLeft, firstScreen] : lowControls, lowControls].map(([left, place]) => [layout.compact ? 0 : left - pageLeft, place]),
        end: Math.max(last, lowControls[1] + controlsSize[1]),
    };
};

const moment = {
    picked: 0.35,
    lifted: 0.5,
    moving: 0.95,
    arrived: 3.9,
    settled: 4.35,
    typing: 4.9,
    typed: 5.7,
    listed: 5.95,
    end: 10.5,
};
const openingMoment = 2.15;

const prompt = '[demo@example website]$ ';
const terminalOpening = [
    `${prompt}tail -n 4 access.log`,
    '203.0.113.24 - - "GET /contact.html" 200',
    '198.51.100.42 - - "GET /blog/" 200',
    '192.0.2.15 - - "GET /css/main.css" 200',
    '203.0.113.81 - - "GET /index.html" 200',
];

// Guide lines run from a slab to its place in the window, as in an exploded drawing.
const guideLength = 100;
const guideInset = 16;

export function mount(host) {
    const calm = matchMedia('(prefers-reduced-motion: reduce)');
    const root = document.createElement('div');
    root.className = 'sc-layers';
    host.append(root);

    let layout;
    let parts;
    let poses;
    let edges;
    let frame = 0;
    let timer = 0;
    let previous = 0;
    let resting = false;
    let visible = true;
    let playing = !calm.matches;
    let choice = null;
    let shownTogether = null;
    let hovered = null;
    let pinned = null;
    let transferIndex = 0;
    let clock = openingMoment;
    let scrollTarget = 0;
    // The place of the page where the section has arrived.
    let arrival = 0;
    const closing = { value: 0, speed: 0 };
    const sinking = { value: 0, speed: 0 };
    const raised = {};
    const written = new Map();
    const section = host.closest('.pulled-apart');
    const wordsElement = section.querySelector('.pulled-apart__words');
    const range = document.createRange();

    const write = (element, property, value) => {
        const key = written.get(element) ?? {};
        if (key[property] === value) return;
        key[property] = value;
        written.set(element, key);
        if (property === 'text') element.textContent = value;
        else element.style.setProperty(property, value);
    };

    const contentOf = {
        toolbar: () => toolbarMarkup(layout),
        terminal: terminalMarkup,
        queue: () => queueMarkup(layout.compact),
        local: () => columnMarkup('local', { files: layout.local, path: localPath }, layout),
        remote: () => columnMarkup('remote', { files: layout.remote, path: remotePath }, layout),
    };
    const boxStyle = ([, , width, height]) => `width:${width}px;height:${height}px`;
    // Where a slab lies in a corner of the window, it is round there.
    const cornerStyle = ([left, top, width, height]) => {
        const [atLeft, atTop] = [left === 0, top === 0];
        const [atRight, atBottom] = [left + width === layout.size[0], top + height === layout.size[1]];
        const corners = [atLeft && atTop, atRight && atTop, atRight && atBottom, atLeft && atBottom];
        return `--corners:${corners.map(round => (round ? '12px' : '0')).join(' ')}`;
    };

    const slabMarkup = name => `
        <div class="sc-layers__slab sc-layers__slab--${name}" data-slab="${name}" aria-hidden="true" style="${boxStyle(layout.slabs[name].rect)};${cornerStyle(layout.slabs[name].rect)}">
            <div class="sc-layers__edge" style="transform:translateZ(${-layout.thickness}px)"></div>
            <div class="sc-layers__glass" ${partNames[name] ? `data-part="${name}"` : ''}>
                <i class="sc-layers__bevel"></i>
                <i class="sc-layers__solid"></i>
                <div class="sc-layers__panel">
                    <div class="sc-layers__content">${contentOf[name]()}</div>
                    ${name === 'local' || name === 'remote' ? `<i class="sc-layers__file-shade" data-receiver="${name}"></i>` : ''}
                </div>
            </div>
            ${partNames[name] ? `<span class="sc-layers__name">${partNames[name]}</span>` : ''}
        </div>`;

    const build = () => {
        written.clear();
        const { compact, slabs, size, grid } = layout;
        const slabNames = Object.keys(slabs);
        root.classList.toggle('sc-layers--compact', compact);
        root.style.setProperty('--frame', `${layout.frame}px`);
        root.innerHTML = `
            <p class="sc-layers__description">The NuiSftp window taken apart: terminal, operation queue, local files and remote files. A file moves from the local column to the remote column while the queue shows its progress.</p>
            <div class="sc-layers__scene">
            <div class="sc-layers__window" role="group" aria-label="Parts of the NuiSftp window" style="width:${size[0]}px;height:${size[1]}px">
                <div class="sc-layers__plate" aria-hidden="true">
                    <div class="sc-layers__ground" style="transform:translateZ(${-layout.plate * 2}px)"></div>
                    <div class="sc-layers__edge" style="transform:translateZ(${-layout.plate}px)"></div>
                    <div class="sc-layers__plate-face">
                        ${slabNames.map(name => `<i class="sc-layers__seat" style="left:${slabs[name].rect[0]}px;top:${slabs[name].rect[1]}px;${boxStyle(slabs[name].rect)}"></i>`).join('')}
                        ${slabNames.map(name => `<i class="sc-layers__shade" data-shade="${name}" style="${boxStyle(slabs[name].rect)}"></i>`).join('')}
                        <i class="sc-layers__file-shade" data-receiver="plate"></i>
                        <i class="sc-layers__solid"></i>
                    </div>
                </div>
                ${slabNames.map(name => `<i class="sc-layers__guide" data-guide="${name} 0"></i><i class="sc-layers__guide" data-guide="${name} 1"></i>`).join('')}
                ${slabNames.map(slabMarkup).join('')}
                <div class="sc-layers__flyer" aria-hidden="true" style="width:${grid.tile[0]}px;height:${grid.tile[1]}px">
                    <div class="sc-layers__edge" style="transform:translateZ(-9px)"></div>
                    <div class="sc-layers__tile sc-layers__tile--flying"></div>
                </div>
                ${slabNames
                    .filter(name => partNames[name])
                    .map(
                        name =>
                            `<button class="sc-layers__part" type="button" data-part="${name}" aria-pressed="false" aria-label="${partNames[name]}" style="${boxStyle(slabs[name].rect)}"></button>`,
                    )
                    .join('')}
            </div>
            </div>
            <div class="sc-layers__controls">
                <button class="sc-layers__action" type="button" data-action="assemble"></button>
                <button class="sc-layers__action sc-layers__action--square" type="button" data-action="play"></button>
            </div>`;

        const find = selector => root.querySelector(selector);
        parts = {
            scene: find('.sc-layers__scene'),
            window: find('.sc-layers__window'),
            plate: find('.sc-layers__plate'),
            flyer: find('.sc-layers__flyer'),
            flyingTile: find('.sc-layers__tile--flying'),
            terminal: find('.sc-layers__terminal'),
            row: find('.sc-layers__row'),
            progressFill: find('.sc-layers__bar-fill'),
            progressText: find('.sc-layers__bar-text'),
            speed: find('[data-field="speed"]'),
            controls: find('.sc-layers__controls'),
            assemble: find('[data-action="assemble"]'),
            play: find('[data-action="play"]'),
            glassOnly: [...root.querySelectorAll('.sc-layers__bevel, .sc-layers__edge')],
            solids: [...root.querySelectorAll('.sc-layers__solid')],
            slabs: slabNames.map(name => {
                const slab = find(`[data-slab="${name}"]`);
                return {
                    name,
                    slab,
                    shade: find(`[data-shade="${name}"]`),
                    part: find(`.sc-layers__part[data-part="${name}"]`),
                    guides: [...root.querySelectorAll(`[data-guide^="${name} "]`)],
                    place: [0, 0, 0],
                    reach: 0,
                    ...slabs[name],
                };
            }),
            shades: Object.fromEntries(
                [...root.querySelectorAll('[data-receiver]')].map(shade => [shade.dataset.receiver, shade]),
            ),
        };
        for (const name of slabNames) raised[name] ??= { value: 0, speed: 0 };
        shownTogether = null;
        showPlaying();
        showTransfer();
    };

    const wantsTogether = () => choice ?? scrollTarget;

    const showTogether = () => {
        const together = wantsTogether() > 0.5;
        if (together === shownTogether) return;
        shownTogether = together;
        parts.assemble.innerHTML = `${icon(together ? 'apart' : 'together', 19)}${together ? 'Take it apart' : 'Put it together'}`;
    };
    const showPlaying = () => {
        parts.play.innerHTML = icon(playing ? 'pause' : 'play', 19);
        parts.play.setAttribute('aria-label', playing ? 'Pause the animation' : 'Play the animation');
    };

    const slabNamed = name => parts.slabs.find(slab => slab.name === name);
    const tileOf = (side, name) => slabNamed(side).slab.querySelector(`[data-file="${name}"]`);

    const fillRow = transfer => {
        const upload = transfer.from === 'local';
        parts.row.querySelector('.sc-layers__row-icon').innerHTML = icon(upload ? 'upload' : 'download', 22);
        parts.row.querySelector('[data-field="from"]').textContent = transfer.name;
        parts.row.querySelector('[data-field="into"]').textContent = upload ? remotePath : localPath;
    };

    const showProgress = (transfer, amount, amountInText) => {
        write(parts.progressFill, 'transform', `translateX(${((amount - 1) * 100).toFixed(2)}%)`);
        parts.row.classList.toggle('is-done', amount >= 1);
        const moved = (transfer.size * amountInText).toFixed(1);
        const percent = (amountInText * 100).toFixed(1);
        write(parts.progressText, 'text', `${moved} ${transfer.unit} - ${transfer.size.toFixed(1)} ${transfer.unit} (${percent}%)`);
        const speed = transfer.size / (moment.arrived - moment.moving);
        write(parts.speed, 'text', amount > 0 && amount < 1 ? `${speed.toFixed(1)} MB/s` : '0 B/s');
    };

    const listing = transfer => `-rw-r--r-- 1 demo demo ${transfer.listed} ${transfer.name}`;
    const linesAfter = count => [
        ...terminalOpening,
        ...transfers.slice(0, count).flatMap(transfer => [`${prompt}ls -lh ${transfer.name}`, listing(transfer)]),
    ];

    const showTransfer = () => {
        const transfer = transfers[transferIndex];
        transfers.forEach((entry, index) => {
            const landing = tileOf(entry.into, entry.name);
            landing.classList.toggle('is-away', index >= transferIndex);
            landing.classList.remove('is-fresh');
            tileOf(entry.from, entry.name).classList.remove('is-picked');
        });
        fillRow(transfer);
        const { name, kind } = layout[transfer.from].find(file => file.name === transfer.name);
        parts.flyingTile.innerHTML = tileContent(name, kind, layout.grid);
    };

    const slotInWindow = (side, name) => {
        const { place } = slabNamed(side);
        const { slot } = layout[side].find(file => file.name === name);
        const [left, top] = slotPosition(slot, layout.grid);
        return [place[0] + left, place[1] + layout.grid.top + top, place[2]];
    };

    // How far the tile is clear of both columns: only then does its shadow reach the plate.
    const clearance = ([left]) => {
        if (layout.compact) return 1;
        const middle = left + layout.grid.tile[0] / 2;
        const covered = ['local', 'remote'].map(side => {
            const { place, rect } = slabNamed(side);
            return Math.max(place[0] - middle, middle - place[0] - rect[2]);
        });
        return clamp(0.5 + Math.min(...covered) / 70);
    };

    const castShade = (receiver, position, height, origin, strongest = 1) => {
        const shade = parts.shades[receiver];
        const above = position[2] - height;
        const strength = strongest * clamp(1 - above / 620) * clamp(above / 6);
        write(
            shade,
            'transform',
            `translate(${(position[0] + above * 0.1 - origin[0]).toFixed(1)}px,${(position[1] + above * 0.16 - origin[1]).toFixed(1)}px) scale(${(1 + above / 700).toFixed(3)})`,
        );
        write(shade, 'opacity', strength.toFixed(3));
    };

    const drawFlight = (transfer, progress, shut) => {
        const start = slotInWindow(transfer.from, transfer.name);
        const end = slotInWindow(transfer.into, transfer.name);
        const lift = easeOut(span(clock, moment.lifted, moment.lifted + 1.1));
        const fall = smooth(span(clock, moment.arrived - 0.75, moment.settled));
        const rise = layout.rise * mix(1, 0.3, shut) * lift * (1 - fall);
        const position = [
            mix(start[0], end[0], progress),
            mix(start[1], end[1], progress),
            mix(start[2], end[2], smooth(progress)) + 3 + rise,
        ];
        write(parts.flyer, 'transform', `translate3d(${position.map(value => value.toFixed(1)).join('px,')}px)`);
        castShade('plate', position, 0, [0, 0], clearance(position));
        for (const side of ['local', 'remote']) castShade(side, position, slabNamed(side).place[2], slabNamed(side).place);
    };

    const drawTerminal = transfer => {
        const command = `ls -lh ${transfer.name}`;
        const typed = Math.round(command.length * span(clock, moment.typing, moment.typed));
        const lines = linesAfter(transferIndex);
        lines.push(`${prompt}${command.slice(0, typed)}`);
        if (clock >= moment.listed) lines.push(listing(transfer), prompt);
        lines[lines.length - 1] += '\u2588';
        write(parts.terminal, 'text', lines.slice(-layout.terminalRows).join('\n'));
    };

    const drawStory = shut => {
        const transfer = transfers[transferIndex];
        const landing = tileOf(transfer.into, transfer.name);
        const flying = clock >= moment.picked && clock < moment.settled;
        const progressAt = time => travel(span(time, moment.moving, moment.arrived));
        const progress = progressAt(clock);

        tileOf(transfer.from, transfer.name).classList.toggle('is-picked', clock < moment.settled + 0.3);
        landing.classList.toggle('is-away', clock < moment.settled);
        landing.classList.toggle('is-fresh', clock >= moment.settled && clock < moment.settled + 0.35);
        write(parts.flyer, 'visibility', flying ? 'visible' : 'hidden');
        if (flying) drawFlight(transfer, progress, shut);
        else for (const shade of Object.values(parts.shades)) write(shade, 'opacity', '0');

        const textClock = progress < 1 ? Math.floor(clock * 11) / 11 : clock;
        showProgress(transfer, progress, progressAt(textClock));
        if (parts.terminal) drawTerminal(transfer);
    };

    // The window moves aside before it turns, and goes down before it goes under the words, so it never crosses them.
    const poseAt = (shut, down) => {
        const moved = smooth(span(shut, 0, 0.66));
        const faced = smooth(span(shut, 0.24, 1));
        const beside = [moved, smooth(span(shut, 0.34, 1)), moved, faced, faced];
        const below = [moved, smooth(span(shut, 0, 0.5)), moved, faced, faced];
        const early = smooth(span(down, 0, 0.72));
        const late = smooth(span(down, 0.3, 1));
        return mixAll(mixAll(poses.open, poses.whole, beside), mixAll(poses.openBelow, poses.wholeBelow, below), [
            late,
            early,
            late,
            smooth(down),
            smooth(down),
        ]);
    };

    // Beside the words the window first moves away from them, then it rises and turns.
    const edgesAt = (shut, down) => {
        const beside = mix(...poses.limits, smooth(span(shut, 0, 0.44)));
        return { left: mix(beside, edges.left, smooth(span(down, 0, 0.5))), right: edges.right };
    };
    // The glass turns into the surfaces of the real app while the slabs come together. Its frame fades away.
    const solidAt = shut => smooth(span(shut, 0.5, 0.94));
    // Between two poses the slabs need more room than in them, so the window gives way at the edges of the page.
    const keptInside = ([left, top, scale, pitch, turn], spread, { left: start, right: end }) => {
        const frame = layout.frame * (1 - solidAt(closing.value));
        const faces = [
            ...plateFaces(layout, spread, pitch, turn),
            ...parts.slabs.flatMap(slab => slabFaces(layout, slab.place, slab, pitch, turn, frame)),
        ];
        const outer = extentOf(faces);
        const fitting = Math.min(scale, (end - start) / (outer.right - outer.left));
        const softness = 320 * closing.value * (1 - closing.value);
        const [least, most] = [start - outer.left * fitting, end - outer.right * fitting];
        const across = clamp(atLeast(atMost(left, most, softness), least, softness), least, most);
        // Once it hangs below the words, nothing of it may rise into them.
        const under = smooth(span(sinking.value, 0.5, 0.9));
        const highest = under ? belowWords(faces, { words: poses.words, ceiling: 0 }, across, fitting, heightsNear) : 0;
        return [across, top + Math.max(0, highest - top) * under, fitting, pitch, turn];
    };

    const active = () => {
        if (closing.value > 0.3) return null;
        const focused = root.querySelector('.sc-layers__part:focus-visible');
        return hovered ?? focused?.dataset.part ?? pinned;
    };

    // A guide stands upright, but is drawn flat on the plate where the eye sees it. An upright
    // element would make the browser cut every slab along its plane.
    const drawGuides = ({ guides, rect, place }, eye, spread) => {
        const height = Math.max(0, place[2] - layout.thickness);
        const reach = height / (eye[2] - height);
        guides.forEach((guide, index) => {
            const across = index ? rect[2] - guideInset : guideInset;
            const along = rect[3] - guideInset;
            const foot = [rect[0] + across, rect[1] + along].map((value, axis) => mix(layout.size[axis] / 2, value, spread));
            const head = [place[0] + across, place[1] + along].map((value, axis) => value + (value - eye[axis]) * reach);
            const length = Math.hypot(head[0] - foot[0], head[1] - foot[1]);
            const angle = Math.atan2(head[1] - foot[1], head[0] - foot[0]);
            write(
                guide,
                'transform',
                `translate3d(${foot[0].toFixed(1)}px,${foot[1].toFixed(1)}px,0.5px) rotate(${angle.toFixed(4)}rad) scaleX(${(length / guideLength).toFixed(4)})`,
            );
        });
    };

    const placeSlab = (slab, index, shut) => {
        const delay = (index / parts.slabs.length) * 0.3;
        const apart = 1 - smooth(span(shut, delay, delay + 0.7));
        const lift = raised[slab.name].value * slab.reach;
        slab.place = [
            slab.rect[0] + slab.apart[0] * apart + slab.sight[0] * lift,
            slab.rect[1] + slab.apart[1] * apart + slab.sight[1] * lift,
            Math.max(1, slab.apart[2] * apart) + slab.sight[2] * lift,
        ];
    };

    const drawSlab = (slab, shut, front, eye, spread) => {
        const height = slab.place[2];
        write(slab.slab, 'transform', `translate3d(${slab.place.map(value => value.toFixed(2)).join('px,')}px)`);
        write(
            slab.shade,
            'transform',
            `translate(${(slab.place[0] + height * 0.1).toFixed(1)}px,${(slab.place[1] + height * 0.16).toFixed(1)}px)`,
        );
        write(slab.shade, 'opacity', (clamp(height / 60) * mix(1, 0.75, clamp(height / 400))).toFixed(3));
        slab.slab.classList.toggle('is-front', front === slab.name);
        slab.slab.classList.toggle('is-focused', Boolean(slab.part?.matches(':focus-visible')));
        slab.slab.classList.toggle('is-behind', Boolean(front) && front !== slab.name);
        drawGuides(slab, eye, spread);
        if (!slab.part) return;
        write(
            slab.part,
            'transform',
            `translate3d(${slab.rect[0] + slab.apart[0]}px,${slab.rect[1] + slab.apart[1]}px,${slab.apart[2] + 2}px)`,
        );
        write(slab.part, 'visibility', shut > 0.3 ? 'hidden' : 'visible');
    };

    const draw = () => {
        const shut = closing.value;
        const spread = mix(layout.plateSpread, 1, smooth(shut));
        parts.slabs.forEach((slab, index) => placeSlab(slab, index, shut));
        const [left, top, scale, pitch, turn] = keptInside(poseAt(shut, sinking.value), spread, edgesAt(shut, sinking.value));
        write(
            parts.window,
            'transform',
            `translate(${left.toFixed(2)}px,${top.toFixed(2)}px) perspective(${(layout.distance * scale).toFixed(1)}px) rotateX(${pitch.toFixed(3)}deg) rotateZ(${turn.toFixed(3)}deg) scale3d(${scale.toFixed(4)},${scale.toFixed(4)},${scale.toFixed(4)}) translate(-50%,-50%)`,
        );
        // One pixel lines break into dashes when a 1x screen shows them at an angle.
        const line = shut === 1 ? 1 : clamp(Math.round(1.55 / (poses.open[2] * devicePixelRatio)), 1, 3);
        write(root, '--hair', `${line}px`);
        write(parts.plate, 'transform', `scale(${spread.toFixed(4)})`);
        const solid = solidAt(shut);
        for (const part of parts.glassOnly) write(part, 'opacity', (1 - solid).toFixed(3));
        for (const part of parts.solids) write(part, 'opacity', solid.toFixed(3));
        root.classList.toggle('is-whole', solid === 1);
        root.classList.toggle('is-still', shut === 1 && sinking.value === scrollTarget);

        const front = active();
        const eye = fromView([0, 0, layout.distance], pitch, turn);
        eye[0] += layout.size[0] / 2;
        eye[1] += layout.size[1] / 2;
        for (const slab of parts.slabs) drawSlab(slab, shut, front, eye, spread);

        const below = sinking.value > 0.5;
        const [upper, lower] = poses.controls;
        write(parts.controls, 'transform', `translate(${(below ? lower : upper).map(value => value.toFixed(0)).join('px,')}px)`);
        const shown = below ? sinking.value * 20 - 19 : 1 - sinking.value * 5;
        write(parts.controls, 'opacity', upper[1] === lower[1] ? '1' : clamp(shown).toFixed(2));
        showTogether();
        drawStory(smooth(shut));
    };

    const advance = (elapsed, sinceLastFrame) => {
        let busy = false;
        if (playing) {
            clock += resting ? sinceLastFrame : elapsed;
            if (clock >= moment.end) {
                clock = 0;
                transferIndex = (transferIndex + 1) % transfers.length;
                showTransfer();
            }
            busy = clock < moment.listed + 0.1;
        }
        const move = (spring, goal, response) => {
            if (!calm.matches) return follow(spring, goal, elapsed, response);
            Object.assign(spring, { value: goal, speed: 0 });
            return false;
        };
        const chosen = choice === null ? 0.34 : 1.15;
        busy = move(closing, wantsTogether(), chosen) || busy;
        busy = move(sinking, scrollTarget, 0.34) || busy;
        const front = active();
        for (const name of Object.keys(raised)) busy = move(raised[name], front === name ? 1 : 0, 0.5) || busy;
        return busy;
    };

    const tick = now => {
        frame = 0;
        const sinceLastFrame = previous ? Math.max(0, now - previous) / 1000 : 0;
        previous = now;
        // Nothing moved during a rest, so the springs start from here.
        const busy = advance(resting ? 0 : Math.min(0.1, sinceLastFrame), sinceLastFrame);
        resting = false;
        draw();
        if (busy) schedule();
        else rest();
    };

    // The pause between two files needs no frames.
    const rest = () => {
        root.classList.remove('is-moving');
        resting = playing;
        if (!playing) previous = 0;
        else timer = setTimeout(schedule, (moment.end - clock) * 1000 + 20);
    };

    const schedule = () => {
        if (!visible || frame) return;
        clearTimeout(timer);
        root.classList.add('is-moving');
        frame = requestAnimationFrame(tick);
    };

    const halt = () => {
        cancelAnimationFrame(frame);
        clearTimeout(timer);
        frame = 0;
        previous = 0;
        resting = false;
    };

    const measure = () => {
        const wanted = layoutFor(innerWidth);
        const rebuilt = layout !== wanted;
        if (rebuilt) {
            layout = wanted;
            build();
        }
        const { clientWidth: width, clientHeight: height } = document.documentElement;
        section.style.setProperty('--sc-layers-width', `${width}px`);
        const bounds = host.getBoundingClientRect();
        const sheet = section.getBoundingClientRect();
        const words = [...wordsElement.children].map(element => {
            range.selectNodeContents(element);
            const box = range.getBoundingClientRect();
            return { left: box.left - bounds.left, right: box.right - bounds.left, bottom: box.bottom - bounds.top };
        });
        // As if the page began with this section: it is laid out for the screen it has when it arrives below the bar.
        const top = navigationSpace;
        arrival = sheet.top + scrollY - top;
        const gutter = Math.min(48, sheet.left);
        edges = { left: gutter - bounds.left, right: width - gutter - bounds.left };
        poses = posesFor(layout, {
            ...edges,
            middle: bounds.width / 2,
            ceiling: 16,
            top,
            bottom: height - top,
            height,
            page: section.clientWidth,
            pageLeft: sheet.left - bounds.left,
            pageRight: sheet.right - bounds.left,
            words,
            calm: calm.matches,
            wordsEnd: Math.max(...words.map(box => box.bottom)),
            wordsSide: Math.max(...words.map(box => box.right)),
        });
        for (const slab of parts.slabs) slab.sight = sightOf(layout, slab);
        section.style.setProperty('--sc-layers-end', `${Math.ceil(poses.end)}px`);
        section.style.setProperty('--sc-layers-rest', `${calm.matches ? 0 : Math.round(height * restShare)}px`);
        section.style.setProperty('--sc-layers-rest-top', `${Math.round(top - poses.scroll[1])}px`);
        readScroll();
        if (rebuilt) {
            closing.value = wantsTogether();
            sinking.value = scrollTarget;
        }
        draw();
    };

    // A choice made with the button holds until scrolling arrives at the same state.
    const readScroll = () => {
        scrollTarget = calm.matches ? 0 : span(scrollY - arrival, ...poses.scroll);
        if (scrollTarget === choice && closing.value === choice) choice = null;
        if (scrollTarget !== sinking.value) schedule();
    };

    const point = event => {
        const part = event.target.closest?.('[data-part]')?.dataset.part ?? null;
        if (event.pointerType === 'touch' || part === hovered) return;
        hovered = part;
        schedule();
    };

    const pin = name => {
        pinned = name;
        for (const { name: partName, part } of parts.slabs) part?.setAttribute('aria-pressed', String(name === partName));
        schedule();
    };

    const press = event => {
        const pressed = event.target.closest('button, [data-part]')?.dataset ?? {};
        if (pressed.action === 'assemble') {
            choice = wantsTogether() > 0.5 ? 0 : 1;
            if (calm.matches) parts.scene.animate([{ opacity: 0 }, { opacity: 1 }], 240);
        }
        if (pressed.action === 'play') {
            playing = !playing;
            showPlaying();
        }
        // A mouse already points at the part, so only touch and the keyboard pin it.
        const pins = pressed.part && event.pointerType !== 'mouse';
        pin(pins && pinned !== pressed.part ? pressed.part : null);
    };

    root.addEventListener('pointerover', point);
    root.addEventListener('pointerleave', point);
    root.addEventListener('focusin', schedule);
    root.addEventListener('focusout', schedule);
    root.addEventListener('click', press);
    root.addEventListener('keydown', event => event.key === 'Escape' && pin(null));
    addEventListener('scroll', readScroll, { passive: true });
    addEventListener('resize', measure, { passive: true });
    calm.addEventListener('change', () => {
        playing = !calm.matches;
        showPlaying();
        measure();
        schedule();
    });
    document.addEventListener('visibilitychange', () => {
        halt();
        if (!document.hidden) schedule();
    });

    const observer = new IntersectionObserver(([entry]) => {
        visible = entry.isIntersecting;
        halt();
        if (visible) schedule();
    });
    observer.observe(root);
    // Fonts arriving late change where the words end, often without changing the size of the element around them.
    const sizes = new ResizeObserver(() => measure());
    document.fonts.addEventListener('loadingdone', () => measure());

    measure();
    sizes.observe(wordsElement);
    schedule();
}
