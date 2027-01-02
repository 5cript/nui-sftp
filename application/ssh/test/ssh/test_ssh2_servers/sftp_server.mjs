#!/usr/bin/env node


// https://github.com/mscdex/ssh2/blob/master/SFTP.md

import ssh2 from 'ssh2';
import util from 'node:util';
import fs from 'node:fs';
import { nanoid } from 'nanoid';
import minimist from 'minimist';
import { makeLogger } from './source/log.mjs';
import { humanFileSize } from './source/human_file_size.mjs';
import CommandLineInterface from './source/cli.mjs';
import { makeSemiHexString } from './source/make_semi_hex_string.mjs';
import { exit } from 'node:process';
import crypto from 'node:crypto';
import { file, directory, symlink, finalizeFakeFs, renameInFakeFs } from './source/fake_file_system.mjs';
import { makeLongName } from './source/sftp_longname.mjs';
import { log } from 'node:console';
import pathUtil from 'node:path';

const { Server, sftp } = ssh2;
const { OPEN_MODE, STATUS_CODE } = ssh2.utils.sftp;

const args = minimist(process.argv.slice(2), {
    alias: {
        p: 'port',
        v: 'verbose',
        l: 'log-file'
    },
    default: {
        port: 0,
        verbose: false,
        'log-file': undefined
    }
});

const port = args.port;
const logMessage = makeLogger(args.verbose, args['log-file']);
logMessage('Starting SFTP server');

const allowedUser = Buffer.from('test');
const allowedPassword = Buffer.from('test');

function checkValue(input, allowed) {
    const autoReject = (input.length !== allowed.length);
    if (autoReject) {
        // Prevent leaking length information by always making a comparison with the
        // same input when lengths don't match what we expect ...
        allowed = input;
    }
    const isMatch = crypto.timingSafeEqual(input, allowed);
    return (!autoReject && isMatch);
}

const fakeFilesystem = finalizeFakeFs({
    ...directory({ name: '' }, [
        directory({ name: 'home' }, [
            directory({ name: 'test' }, [
                directory({ name: 'Documents' }, [
                    file('doc1.txt', 'Document 1 content'),
                    file('doc2.txt', 'Document 2 content')
                ]),
                directory({ name: 'Downloads' }, [
                    file('file1.zip', 'Fake zip content'),
                    file('file2.tar.gz', 'Fake tar.gz content')
                ]),
                directory({ name: 'Pictures' }, [
                    file('image1.png', 'Fake image content'),
                    file('image2.jpg', 'Fake image content')
                ]),
                directory({ name: 'Music' }, [
                    file('song1.mp3', 'Fake song content'),
                    file('song2.wav', 'Fake song content')
                ]),
                directory({ name: 'Videos' }, [
                    file('video1.mp4', 'Fake video content'),
                    file('video2.avi', 'Fake video content')
                ]),
                directory({ name: 'Desktop' }, [
                    file('shortcut1.lnk', 'Fake shortcut content'),
                    file('shortcut2.lnk', 'Fake shortcut content')
                ]),
                symlink('link_to_doc1.txt', '/home/user/Documents/doc1.txt'),
                // Fixtures used by upload/download symlink tests:
                symlink('link_to_file1.txt', '/home/test/file1.txt'),
                symlink('link_to_documents', '/home/test/Documents'),
                symlink('dangling_link', '/home/test/does_not_exist.txt'),
                file('file1.txt', 'Fake file content'),
                file('file2.txt', 'Fake file content'),
                file('large.txt', (() => {
                    const size = 65536;
                    const repeatable = 'abcdefghijklmnopqrstuvwxyz';
                    const division = Math.floor(size / repeatable.length);
                    const mod = size % repeatable.length;
                    return repeatable.repeat(division) + repeatable.slice(0, mod);
                })())
            ]),
            directory({ name: 'deutsch' }, [
                directory({ name: '.config' }, [
                    file('user-dirs.dirs', [
                        '# This file is written by xdg-user-dirs-update',
                        'XDG_DESKTOP_DIR="$HOME/Schreibtisch"',
                        'XDG_DOWNLOAD_DIR="$HOME/Downloads"',
                        'XDG_TEMPLATES_DIR="$HOME/"',
                        'XDG_DOCUMENTS_DIR="$HOME/Dokumente"',
                        'XDG_MUSIC_DIR="/srv/musik"',
                        'XDG_PICTURES_DIR="$HOME/Bilder"',
                        'XDG_VIDEOS_DIR="$HOME/Videos"',
                        ''
                    ].join('\n'))
                ]),
                directory({ name: 'Schreibtisch' }, []),
                directory({ name: 'Downloads' }, []),
                directory({ name: 'Dokumente' }, []),
                directory({ name: 'Bilder' }, []),
                directory({ name: 'Videos' }, [])
            ])
        ]),
        directory({ name: 'Users' }, [
            directory({ name: 'test' }, [
                file('mac.txt', 'Fake mac content')
            ])
        ]),
        directory({ name: 'etc' }, [
            file('passwd', 'Fake passwd content'),
            file('hosts', 'Fake hosts content')
        ]),
        directory({ name: 'var' }, [
            directory({ name: 'log' }, [
                file('syslog', 'Fake syslog content'),
                file('auth.log', 'Fake auth.log content')
            ])
        ])
    ])
});

logMessage(fakeFilesystem);
logMessage(`Find /home/test/Documents: ${util.inspect(fakeFilesystem.find('/home/test/Documents'))}`);

class Handle {
    constructor(path, openType) {
        this.id = nanoid();
        this.path = path;
        this.remainingReadDirEntries = null;
        this.openType = openType;

        logMessage(`Handle created for ${path} with id ${this.id}`);

        if (this.openType !== 'file' && this.openType !== 'dir') {
            throw new Error('Invalid openType').trace();
        }
    }

    idAsBuffer() {
        return Buffer.from(this.id, 'utf8');
    }
}

let defaultPath = '/home/test';
/** The umask new files get, none unless a test sets one. */
let umask = 0;
// 'conforming', 'relative', 'empty' or 'failure'. Emulates servers answering REALPATH "." incorrectly.
let realpathDotMode = 'conforming';

// Fault injection and server behaviour switches, configured over the command line interface.
const faults = {
    failReadsAfter: null,
    // READs after this many bytes are never answered, like a server that hangs mid transfer.
    stallReadsAfter: null,
    // Largest answer to a READ, null for what was asked. Emulates servers that answer reads short.
    capReads: null,
    failWritesAfter: null,
    // WRITEs after this many bytes are never answered, like a server that hangs mid transfer.
    stallWritesAfter: null,
    dropAfterBytes: null,
    failRenames: false,
    // Renames that still succeed before failRenames applies, null for none.
    renamesBeforeFailure: null,
    // Renames that fail before renames succeed again, null for all.
    renamesFailing: null,
    failHardlinks: false,
    // The status failing hard links answer, permission denied unless set.
    hardlinkFailureStatus: null,
    failRemoves: false,
    // CLOSE closes the handle but answers failure, like a network filesystem reporting a deferred write error.
    failCloses: false,
    // Closes that fail before closes succeed again, null for all.
    closesFailing: null,
    deniedDirectories: new Set(),
    deniedStats: new Set(),
    // STAT of these paths is never answered, like a server that hangs on them.
    unansweredStats: new Set(),
    // STAT of these paths ends the SFTP channel instead of answering, like an SFTP server process that dies.
    endingStats: new Set(),
    // A missing path below a missing directory answers NO_SUCH_PATH, like servers of SFTP versions 4 to 6.
    answerNoSuchPath: false,
    bytesRead: 0,
    bytesWritten: 0,
    // copy-data requests that still succeed before they fail with FAILURE, null for no failure.
    copiesBeforeFailure: null,
    // copy-data copies one byte less than asked and says it succeeded.
    shortenCopies: false,
    // What answers a copy-data instead of its status, see answerCopyWrongly.
    copyAnswer: null,
    failSetAttributes: false,
    // SFTP requests of a session channel that are still granted before they are refused, null for all.
    sftpRequestsBeforeRefusal: null,
    // Session channels that are still opened before they are refused as by MaxSessions, null for all.
    sessionsBeforeRefusal: null,
};
// The copy-data requests carried out, as {offset, length}.
let copies = [];
// The name of the request the server gets stuck at until releaseRequest, null for none. Extended requests go by the
// name of their extension. What the client sends behind it on the same channel waits as well, as for a busy server.
let heldRequestName = null;
// One queue per channel that is stuck, its first entry is the request the server is stuck at.
const heldQueues = new Set();
let heldRequestCount = 0;
const clients = new Set();
// What answers the session channels that were asked for while holdSessions is on, null while it is off.
let heldSessions = null;
// The CLOSE requests that are still answered before the channel ends right behind the answer, null for all.
let closesBeforeEnd = null;
// Called after every request the server received or got stuck at.
const requestWatchers = new Set();
const tellRequestWatchers = () => {
    for (const watcher of [...requestWatchers])
        watcher();
};
// Resolves once the condition holds, or after timeoutMs, with what describe returns then.
const waitForRequestState = (condition, describe, timeoutMs = 5000) => new Promise((resolve) => {
    const finish = () => {
        requestWatchers.delete(check);
        clearTimeout(timer);
        resolve(describe());
    };
    const check = () => {
        if (condition())
            finish();
    };
    const timer = setTimeout(finish, timeoutMs);
    requestWatchers.add(check);
    check();
});
// True when a request limited by a countdown is refused.
const refuses = (countdown) => {
    if (faults[countdown] === null)
        return false;
    if (faults[countdown] === 0)
        return true;
    --faults[countdown];
    return false;
};
// Extension name to extension data, announced in the VERSION packet.
const advertisedExtensions = {};
// Requests by their packet type since the last resetRequestCounts.
let requestCounts = {};
// SFTP sessions whose channel the client has not ended yet.
let openSftpSessions = 0;
// Session channels of any use, a client that forgets one never closes it.
let openSessions = 0;
// Called after every change of openSftpSessions.
const openSftpSessionsWatchers = new Set();
const changeOpenSftpSessions = (change) => {
    openSftpSessions += change;
    for (const watcher of openSftpSessionsWatchers)
        watcher();
};
// WRITEs left unanswered by stallWritesAfter.
let unansweredWrites = 0;
// Called after every WRITE left unanswered.
const unansweredWritesWatchers = new Set();
const leaveWriteUnanswered = () => {
    ++unansweredWrites;
    for (const watcher of unansweredWritesWatchers)
        watcher();
};
// The flags of the last OPEN as they came over the wire, null before the first.
let lastOpenFlags = null;

// True when this rename has to fail. Counts down the renames allowed before failing.
const renameFails = () => {
    if (!faults.failRenames)
        return false;
    if (faults.renamesBeforeFailure !== null && faults.renamesBeforeFailure > 0) {
        --faults.renamesBeforeFailure;
        return false;
    }
    if (faults.renamesFailing !== null) {
        if (faults.renamesFailing === 0)
            return false;
        --faults.renamesFailing;
    }
    return true;
};

const lengthPrefixed = (text) => {
    const body = Buffer.from(text, 'utf8');
    const header = Buffer.alloc(4);
    header.writeUInt32BE(body.length);
    return Buffer.concat([header, body]);
};

// Reads the fields of a copy-data request, undefined when it is malformed.
const readCopyData = (data) => {
    let offset = 0;
    const text = () => {
        const length = data.readUInt32BE(offset);
        offset += 4 + length;
        if (offset > data.length)
            throw new RangeError('A text goes past the end');
        return data.toString('utf8', offset - length, offset);
    };
    const number = () => {
        offset += 8;
        return Number(data.readBigUInt64BE(offset - 8));
    };
    try {
        return { source: text(), readOffset: number(), length: number(), destination: text(), writeOffset: number() };
    } catch (error) {
        return undefined;
    }
};

// Sends an SFTP message with a type and body of the caller's choice.
const sendMessage = (sftpStream, type, body) => {
    const header = Buffer.alloc(5);
    header.writeUInt32BE(body.length + 1);
    header[4] = type;
    sftpStream._protocol.channelData(sftpStream.outgoing.id, Buffer.concat([header, body]));
};

const statusType = 101;
const handleType = 102;

const answerCopyWrongly = (client, sftpStream, reqid) => {
    const id = Buffer.alloc(4);
    id.writeUInt32BE(reqid);
    switch (faults.copyAnswer) {
        case 'unknownId':
            id.writeUInt32BE(reqid + 1000);
            return sendMessage(sftpStream, statusType, Buffer.concat([id, Buffer.alloc(4)]));
        case 'wrongType':
            return sendMessage(sftpStream, handleType, Buffer.concat([id, lengthPrefixed('handle')]));
        case 'truncated':
            return sendMessage(sftpStream, statusType, id);
        case 'oversized':
            return sftpStream._protocol.channelData(sftpStream.outgoing.id, Buffer.from([0x7f, 0xff, 0xff, 0xff, statusType]));
        case 'endChannel':
            return sftpStream.end();
        case 'dropConnection':
            return client.end();
        default:
            throw new Error(`No such answer: ${faults.copyAnswer}`);
    }
};

const readLengthPrefixedStrings = (data, count) => {
    const strings = [];
    let offset = 0;
    for (let index = 0; index < count; ++index) {
        if (!data || offset + 4 > data.length)
            return undefined;
        const length = data.readUInt32BE(offset);
        offset += 4;
        if (offset + length > data.length)
            return undefined;
        strings.push(data.toString('utf8', offset, offset + length));
        offset += length;
    }
    return strings;
};

// ssh2 always answers INIT with a VERSION packet without extensions, so the packet is replaced
// on its way out when extensions are advertised.
const advertiseExtensions = (sftpStream) => {
    const names = Object.keys(advertisedExtensions);
    if (names.length === 0)
        return;
    const protocol = sftpStream._protocol;
    const originalChannelData = protocol.channelData;
    protocol.channelData = function (id, data) {
        const versionPacketType = 2;
        if (id === sftpStream.outgoing.id && data.length === 9 && data[4] === versionPacketType) {
            protocol.channelData = originalChannelData;
            const parts = [Buffer.from([versionPacketType, 0, 0, 0, 3])];
            for (const name of names)
                parts.push(lengthPrefixed(name), lengthPrefixed(advertisedExtensions[name]));
            const body = Buffer.concat(parts);
            const header = Buffer.alloc(4);
            header.writeUInt32BE(body.length);
            return originalChannelData.call(protocol, id, Buffer.concat([header, body]));
        }
        return originalChannelData.call(protocol, id, data);
    };
};

// Resolves every symlink on the way like realpath, undefined when a component does not exist.
const canonicalize = (path, depth = 0) => {
    if (depth > 40)
        return undefined;
    const parts = path.split('/').filter(part => part.length > 0 && part !== '.');
    let current = '/';
    for (let index = 0; index < parts.length; ++index) {
        if (parts[index] === '..') {
            current = pathUtil.posix.dirname(current);
            continue;
        }
        const candidate = pathUtil.posix.join(current, parts[index]);
        const entry = fakeFilesystem.find(candidate);
        if (entry === undefined)
            return undefined;
        if (entry.type === 'symlink') {
            const target = entry.target.startsWith('/') ? entry.target : pathUtil.posix.join(current, entry.target);
            const rest = parts.slice(index + 1).join('/');
            return canonicalize(rest.length > 0 ? `${target}/${rest}` : target, depth + 1);
        }
        current = candidate;
    }
    return current;
};

const resolveFileName = (path) => {
    if (path === '.') {
        return defaultPath;
    }
    if (path.startsWith('/')) {
        return path;
    }
    const nonNormalized = pathUtil.join(defaultPath, path);
    const normalized = pathUtil.normalize(nonNormalized);
    const linuxified = normalized.replace(/\\/g, '/');
    return linuxified;
}

const noSuchPathStatus = 10;

// ssh2 sends only the status codes of SFTP version 3, so a NO_SUCH_FILE status goes through ssh2, which keeps its flow
// control, and gets its code replaced on the way out. A status ssh2 had to buffer goes out unchanged later.
function sendStatusCode(sftpStream, reqid, code) {
    const protocol = sftpStream._protocol;
    const chunks = [];
    sftpStream._protocol = { channelData: (_id, data) => chunks.push(Buffer.from(data)) };
    try {
        sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
    } finally {
        sftpStream._protocol = protocol;
    }
    const packet = Buffer.concat(chunks);
    const codeOffset = 9;
    if (packet.length < codeOffset + 4)
        return;
    packet.writeUInt32BE(code, codeOffset);
    protocol.channelData(sftpStream.outgoing.id, packet);
}

function sendMissing(sftpStream, reqid, path) {
    if (faults.answerNoSuchPath && fakeFilesystem.find(pathUtil.posix.dirname(path)) === undefined)
        return sendStatusCode(sftpStream, reqid, noSuchPathStatus);
    return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
}

const server = new Server({
    hostKeys: [fs.readFileSync('key.private')],
    debug: (message) => {
        logMessage(`Debug: ${message}`);
    }
}, (client) => {
    logMessage('Client connected!');
    // SFTP is strictly request/response with one write in flight per file on the client
    // side. With Nagle enabled every 32 KiB write stalls for a delayed-ACK period, which
    // capped the mock at roughly 300 KB/s and made larger transfers hit the kill timer.
    client.setNoDelay(true);

    client.on('authentication', (ctx) => {
        let allowed = true;
        if (!checkValue(Buffer.from(ctx.username), allowedUser))
            allowed = false;

        logMessage(`User and password: ${ctx.username} ${ctx.password}`);
        logMessage(`Method: ${ctx.method}`);

        switch (ctx.method) {
            case 'password':
                {
                    if (!checkValue(Buffer.from(ctx.password), allowedPassword)) {
                        logMessage('Rejecting password');
                        return ctx.reject();
                    }
                    else {
                        logMessage('Accepting password');
                        ctx.accept();
                    }
                    break;
                }
            default:
                {
                    logMessage('Accepting any other method');
                    return ctx.accept();
                }
        }
    });

    clients.add(client);

    client.on('ready', () => {
        logMessage('Client authenticated!');

        client.on('session', (accept, reject) => {
            if (refuses('sessionsBeforeRefusal')) {
                logMessage('Fault: refusing a session channel');
                return reject();
            }
            if (heldSessions !== null) {
                logMessage('Fault: leaving a session channel without an answer');
                heldSessions.push(() => openSession(accept));
                return;
            }
            openSession(accept);
        });

        const openSession = (accept) => {
            const session = accept();
            ++openSessions;
            session.on('close', () => --openSessions);

            session.on('sftp', (accept, reject) => {
                if (refuses('sftpRequestsBeforeRefusal')) {
                    logMessage('Fault: refusing the SFTP subsystem');
                    return reject();
                }
                logMessage('Client SFTP session');

                const handles = new Map();
                const sftpStream = accept();
                changeOpenSftpSessions(1);
                sftpStream.once('end', () => {
                    changeOpenSftpSessions(-1);
                });
                advertiseExtensions(sftpStream);
                const emit = sftpStream.emit.bind(sftpStream);
                let heldQueue = null;
                const receive = (event, args) => {
                    if (heldQueue !== null) {
                        heldQueue.push([event, args]);
                        tellRequestWatchers();
                        return true;
                    }
                    if (heldRequestName !== null && heldRequestName === (event === 'EXTENDED' ? args[1] : event)) {
                        logMessage(`Fault: getting stuck at ${heldRequestName}`);
                        heldQueue = [[event, args]];
                        heldQueue.release = () => {
                            const [first, ...others] = heldQueue;
                            heldQueues.delete(heldQueue);
                            heldQueue = null;
                            emit(first[0], ...first[1]);
                            for (const [event, args] of others)
                                receive(event, args);
                        };
                        heldQueues.add(heldQueue);
                        ++heldRequestCount;
                        tellRequestWatchers();
                        return true;
                    }
                    const heard = emit(event, ...args);
                    tellRequestWatchers();
                    return heard;
                };
                sftpStream.emit = (event, ...args) => {
                    if (typeof event !== 'string' || !/^[A-Z]+$/.test(event))
                        return emit(event, ...args);
                    requestCounts[event] = (requestCounts[event] ?? 0) + 1;
                    return receive(event, args);
                };
                sftpStream.on('OPEN', (reqid, filename, flags, attrs) => {
                    filename = resolveFileName(filename);

                    logMessage('OPEN', filename, flags, attrs);
                    lastOpenFlags = flags;

                    let result = fakeFilesystem.find(filename);
                    // OPEN follows symlinks like a real server.
                    if (result !== undefined && result.type === 'symlink') {
                        filename = result.target;
                        result = fakeFilesystem.find(filename);
                    }
                    if (result === undefined) {
                        const anyWriteFlag = flags & (OPEN_MODE.WRITE | OPEN_MODE.TRUNC | OPEN_MODE.CREAT | OPEN_MODE.APPEND);
                        if (anyWriteFlag) {
                            const parentPath = pathUtil.dirname(filename);
                            const parent = fakeFilesystem.find(parentPath);
                            if (parent === undefined || parent.type !== 'directory') {
                                logMessage('Parent not found');
                                return sendMissing(sftpStream, reqid, filename);
                            }

                            const name = pathUtil.basename(filename);
                            // Like open(2): the umask cuts the mode a new file is created with.
                            const created = attrs && attrs.mode !== undefined ? { ...attrs, mode: attrs.mode & ~umask } : attrs;
                            parent.insert(file(name, '', created));
                        }
                        else if (flags & OPEN_MODE.READ) {
                            logMessage('File not found');
                            return sendMissing(sftpStream, reqid, filename);
                        }
                    } else {
                        // Like a real server: CREAT with EXCL refuses anything that exists.
                        if ((flags & OPEN_MODE.CREAT) && (flags & OPEN_MODE.EXCL)) {
                            logMessage('Exists, EXCL given');
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        }
                        // Like OpenSSH: a directory opens for reading, only the READ fails.
                        const writes = flags & (OPEN_MODE.WRITE | OPEN_MODE.APPEND);
                        if (result.type !== 'file' && (result.type !== 'directory' || writes)) {
                            logMessage('Not a file');
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        }

                        if (flags & OPEN_MODE.WRITE) {
                            if (flags & OPEN_MODE.TRUNC) {
                                result.content = Buffer.alloc(0);
                                result.stat.size = 0;
                            }
                        }
                    }

                    const handle = new Handle(filename, 'file');
                    handles.set(handle.id, handle);
                    sftpStream.handle(reqid, handle.idAsBuffer());
                });

                sftpStream.on('WRITE', (reqid, handleRaw, offset, data) => {
                    const handleString = handleRaw.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    const handle = handles.get(handleString);
                    if (!handle) {
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    // Before the offset check, which would answer the writes behind an unanswered one.
                    if (faults.stallWritesAfter !== null && faults.bytesWritten >= faults.stallWritesAfter) {
                        logMessage('Fault: leaving WRITE unanswered');
                        return leaveWriteUnanswered();
                    }

                    // Fake the write operation
                    const result = fakeFilesystem.find(handle.path);
                    if (result === undefined) {
                        logMessage('File not found');
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }

                    const size = result.stat.size;
                    if (offset > size) {
                        logMessage('Invalid offset');
                        return sftpStream.status(reqid, STATUS_CODE.EOF);
                    }

                    if (faults.dropAfterBytes !== null && faults.bytesRead + faults.bytesWritten >= faults.dropAfterBytes) {
                        logMessage('Fault: dropping the connection during WRITE');
                        return client.end();
                    }
                    if (faults.failWritesAfter !== null && faults.bytesWritten >= faults.failWritesAfter) {
                        logMessage('Fault: failing WRITE');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    faults.bytesWritten += data.length;

                    // Simulate writing data to the file at the specified offset.
                    // Keep content as Buffer end-to-end; converting to UTF-8 strings
                    // here would corrupt any byte > 0x7F (replacement char), which
                    // breaks every binary payload (gzip, bzip2, zstd, ...).
                    // Overwrite in place when the write fits; only grow the buffer
                    // when the write extends past the current end.
                    const end = offset + data.length;
                    if (end <= result.content.length) {
                        data.copy(result.content, offset);
                    } else {
                        result.content = Buffer.concat([result.content.slice(0, offset), data]);
                    }
                    result.stat.size = result.content.length;

                    sftpStream.status(reqid, STATUS_CODE.OK);

                    logMessage(`Write to file at offset ${offset}: ${data.length} bytes`);
                });

                sftpStream.on('READ', (reqid, handleRaw, offset, length) => {
                    logMessage('READ: ', handleRaw, offset, length);

                    const handleString = handleRaw.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const handle = handles.get(handleString);
                    if (!handle) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const result = fakeFilesystem.find(handle.path);
                    if (result === undefined) {
                        logMessage('File not found');
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }

                    if (result.type === 'directory') {
                        logMessage('Is a directory');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const size = result.stat.size;
                    if (offset >= size) {
                        logMessage(`Offset ${offset} beyond end of file ${size}: sending EOF.`);
                        return sftpStream.status(reqid, STATUS_CODE.EOF);
                    }

                    // result.content is a Buffer; slice() returns a Buffer view —
                    // send it directly without UTF-8 round-tripping.
                    if (faults.dropAfterBytes !== null && faults.bytesRead + faults.bytesWritten >= faults.dropAfterBytes) {
                        logMessage('Fault: dropping the connection during READ');
                        return client.end();
                    }
                    if (faults.stallReadsAfter !== null && faults.bytesRead >= faults.stallReadsAfter) {
                        logMessage('Fault: leaving READ unanswered');
                        return;
                    }
                    if (faults.failReadsAfter !== null && faults.bytesRead >= faults.failReadsAfter) {
                        logMessage('Fault: failing READ');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const answered = faults.capReads === null ? length : Math.min(length, faults.capReads);
                    const data = result.content.slice(offset, Math.min(offset + answered, size));
                    faults.bytesRead += data.length;
                    logMessage(`Read ${data.length} bytes from offset ${offset}`);

                    sftpStream.data(reqid, data);
                });

                sftpStream.on('CLOSE', (reqid, handleRaw) => {
                    const handleString = handleRaw.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    handles.delete(handleString);

                    if (faults.failCloses && faults.closesFailing !== 0) {
                        if (faults.closesFailing !== null)
                            --faults.closesFailing;
                        logMessage('Fault: failing close');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    sftpStream.status(reqid, STATUS_CODE.OK);
                    if (closesBeforeEnd !== null && --closesBeforeEnd === 0)
                        sftpStream.end();

                    logMessage('File closed');
                });

                sftpStream.on('REALPATH', (reqid, path) => {
                    if (path === '.' && realpathDotMode !== 'conforming') {
                        if (realpathDotMode === 'failure')
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        const filename = realpathDotMode === 'relative' ? 'test' : '';
                        return sftpStream.name(reqid, [{ filename, longname: filename, attrs: {} }]);
                    }

                    path = canonicalize(resolveFileName(path));
                    const result = path === undefined ? undefined : fakeFilesystem.find(path);

                    if (result === undefined) {
                        logMessage(`Path not found: ${path}`);
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }

                    logMessage('REALPATH', path, result);

                    const name = [{
                        filename: path,
                        longname: makeLongName(result),
                        attrs: result.stat
                    }];

                    logMessage(name);

                    sftpStream.name(reqid, name);
                });

                sftpStream.on('STAT', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('STAT', path);

                    if (faults.unansweredStats.has(path)) {
                        logMessage('Fault: leaving STAT unanswered');
                        return;
                    }
                    if (faults.endingStats.has(path)) {
                        logMessage('Fault: ending the SFTP channel');
                        return sftpStream.end();
                    }

                    const result = fakeFilesystem.find(path);
                    if (result === undefined) {
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }

                    // STAT follows symlinks — return the target's attrs (or NO_SUCH_FILE for
                    // a dangling link). Only ONE reply must be sent per request.
                    if (result.type === 'symlink') {
                        const find2 = fakeFilesystem.find(result.target);
                        if (find2 === undefined) {
                            logMessage('Target not found (dangling link)');
                            return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                        }
                        return sftpStream.attrs(reqid, find2.stat);
                    }

                    sftpStream.attrs(reqid, result.stat);
                });

                sftpStream.on('OPENDIR', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('OPENDIR', path);

                    if (faults.deniedDirectories.has(path)) {
                        logMessage('Fault: permission denied');
                        return sftpStream.status(reqid, STATUS_CODE.PERMISSION_DENIED);
                    }

                    const result = fakeFilesystem.find(path);
                    if (result === undefined || result.type !== 'directory') {
                        logMessage('Not a directory');
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }

                    const handle = new Handle(path, 'dir');
                    handles.set(handle.id, handle);

                    logMessage(`Opening directory with handle ${handle.id}`);
                    sftpStream.handle(reqid, handle.idAsBuffer());
                });

                sftpStream.on('READDIR', (reqid, handleRaw) => {
                    const handleString = handleRaw.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    const handle = handles.get(handleString);
                    if (!handle) {
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    let path;
                    if (handle.remainingReadDirEntries === null) {
                        path = handle.path;

                        const result = fakeFilesystem.find(path);

                        if (result === undefined || result.type !== 'directory') {
                            logMessage('READDIR', path, 'Not a directory');
                            return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                        }

                        handle.remainingReadDirEntries = result.children.map((child) => {
                            return {
                                filename: child.name,
                                longname: makeLongName(child),
                                attrs: child.stat,
                                rawName: child.rawName
                            };
                        });
                    }

                    if (Array.isArray(handle.remainingReadDirEntries) && handle.remainingReadDirEntries.length !== 0) {
                        const entries = handle.remainingReadDirEntries.splice(0, 10);
                        logMessage(`Sending ${entries.length} entries`);
                        logMessage(entries);
                        logMessage(`Remaining entries: ${handle.remainingReadDirEntries.length}`);
                        sendNames(sftpStream, reqid, entries);
                        return;
                    }

                    sftpStream.status(reqid, STATUS_CODE.EOF);
                });

                sftpStream.on('REMOVE', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('REMOVE', path);

                    const result = fakeFilesystem.find(path);
                    if (result === undefined) {
                        logMessage('File not found');
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }
                    if (result.type === 'directory') {
                        logMessage('Cannot remove directories');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    if (faults.failRemoves) {
                        logMessage('Fault: failing REMOVE');
                        return sftpStream.status(reqid, STATUS_CODE.PERMISSION_DENIED);
                    }

                    result.parent.removeChild(result.name);

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('RENAME', (reqid, oldPath, newPath) => {
                    oldPath = resolveFileName(oldPath);
                    newPath = resolveFileName(newPath);

                    logMessage('RENAME', oldPath, newPath);

                    if (renameFails()) {
                        logMessage('Fault: failing RENAME');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const oldResult = fakeFilesystem.find(oldPath);
                    if (oldResult === undefined) {
                        logMessage('Old file not found');
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    }
                    const newResult = fakeFilesystem.find(newPath);
                    if (newResult !== undefined) {
                        logMessage('New file already exists');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    renameInFakeFs(oldResult, newPath);

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('EXTENDED', (reqid, name, data) => {
                    logMessage('EXTENDED', name);

                    if (!Object.hasOwn(advertisedExtensions, name))
                        return sftpStream.status(reqid, STATUS_CODE.OP_UNSUPPORTED);

                    if (name === 'copy-data') {
                        const request = readCopyData(data);
                        if (request === undefined)
                            return sftpStream.status(reqid, STATUS_CODE.BAD_MESSAGE);
                        const source = fakeFilesystem.find(handles.get(request.source)?.path ?? '');
                        const destination = fakeFilesystem.find(handles.get(request.destination)?.path ?? '');
                        if (!handles.has(request.source) || !handles.has(request.destination) || !source || !destination)
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        if (faults.copyAnswer !== null)
                            return answerCopyWrongly(client, sftpStream, reqid);
                        if (refuses('copiesBeforeFailure')) {
                            logMessage('Fault: failing copy-data');
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        }
                        copies.push({ offset: request.readOffset, length: request.length });
                        const asked = faults.shortenCopies ? request.length - 1 : request.length;
                        // A length of 0 copies the rest, like OpenSSH.
                        const end = request.length === 0 ? source.content.length : request.readOffset + asked;
                        const piece = source.content.subarray(request.readOffset, end);
                        destination.content = Buffer.concat([
                            destination.content.subarray(0, request.writeOffset),
                            piece,
                            destination.content.subarray(request.writeOffset + piece.length),
                        ]);
                        destination.stat.size = destination.content.length;
                        const cameToEnd = piece.length < asked && request.length !== 0;
                        return sftpStream.status(reqid, cameToEnd ? STATUS_CODE.EOF : STATUS_CODE.OK);
                    }

                    const paths = readLengthPrefixedStrings(data, 2);
                    if (paths === undefined)
                        return sftpStream.status(reqid, STATUS_CODE.BAD_MESSAGE);
                    const oldPath = resolveFileName(paths[0]);
                    const newPath = resolveFileName(paths[1]);

                    const oldResult = fakeFilesystem.find(oldPath);
                    if (oldResult === undefined)
                        return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                    const newResult = fakeFilesystem.find(newPath);

                    if (name === 'posix-rename@openssh.com') {
                        if (renameFails()) {
                            logMessage('Fault: failing posix-rename');
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        }
                        if (newResult !== undefined) {
                            if (newResult.type === 'directory' && (oldResult.type !== 'directory' || newResult.children.length > 0))
                                return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                            newResult.parent.removeChild(newResult.name);
                        }
                        renameInFakeFs(oldResult, newPath);
                        return sftpStream.status(reqid, STATUS_CODE.OK);
                    }

                    if (name === 'hardlink@openssh.com') {
                        if (faults.failHardlinks) {
                            logMessage('Fault: failing hardlink');
                            return sftpStream.status(reqid, faults.hardlinkFailureStatus ?? STATUS_CODE.PERMISSION_DENIED);
                        }
                        if (newResult !== undefined || oldResult.type !== 'file')
                            return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                        const parent = fakeFilesystem.find(pathUtil.dirname(newPath));
                        if (parent === undefined || parent.type !== 'directory')
                            return sftpStream.status(reqid, STATUS_CODE.NO_SUCH_FILE);
                        parent.insert(file(pathUtil.basename(newPath), oldResult.content, oldResult.stat));
                        return sftpStream.status(reqid, STATUS_CODE.OK);
                    }

                    return sftpStream.status(reqid, STATUS_CODE.OP_UNSUPPORTED);
                });

                sftpStream.on('MKDIR', (reqid, path, attrs) => {
                    path = resolveFileName(path);

                    logMessage('MKDIR', path);

                    const result = fakeFilesystem.find(path);
                    if (result !== undefined) {
                        logMessage('File already exists');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const parentPath = path.split('/').slice(0, -1).join('/');
                    const parent = fakeFilesystem.find(parentPath);
                    if (parent === undefined || parent.type !== 'directory') {
                        logMessage('Parent not found');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    // Like mkdir(2): the requested mode, 0755 when none was sent.
                    const mode = attrs && attrs.mode !== undefined ? attrs.mode : undefined;
                    parent.insert(directory({ name: pathUtil.basename(path), stat: { mode } }));

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('RMDIR', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('RMDIR', path);

                    const result = fakeFilesystem.find(path);
                    if (result === undefined || result.type !== 'directory') {
                        logMessage('Not a directory');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    if (result.children.length > 0) {
                        logMessage('Directory not empty');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    result.parent.removeChild(result.name);

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('READLINK', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('READLINK', path);

                    const result = fakeFilesystem.find(path);
                    if (result === undefined || result.type !== 'symlink') {
                        logMessage('Not a symlink');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    // Dangling links are legal: return just the raw target literal even when
                    // nothing exists at the target path.
                    const target = result.target;
                    const find2 = fakeFilesystem.find(target);

                    if (find2 === undefined) {
                        logMessage('Target not found (dangling link) — returning literal anyway');
                        sftpStream.name(reqid, [{ filename: target, longname: target, attrs: {} }]);
                        return;
                    }

                    sftpStream.name(reqid, [{ filename: target, longname: makeLongName(find2), attrs: find2.stat }]);
                });

                // ssh2 emits SYMLINK arguments in OpenSSH wire order: (linkPath, target),
                // NOT (target, linkPath) as the standard SFTP v3 spec reads. libssh's
                // sftp_symlink sends in the OpenSSH order by default.
                sftpStream.on('SYMLINK', (reqid, linkPath, targetPath) => {
                    linkPath = resolveFileName(linkPath);
                    targetPath = resolveFileName(targetPath);

                    logMessage('SYMLINK link=', linkPath, 'target=', targetPath);

                    // Target is allowed to not exist — dangling links are a valid scenario.

                    const link = fakeFilesystem.find(linkPath);
                    if (link !== undefined) {
                        logMessage('Link already exists');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    };

                    // insertDeep(path, entry) inserts `entry` into the directory whose
                    // last path segment matches the final path component — i.e. pass the
                    // FULL link path (including the leaf name), not the parent directory.
                    const element = symlink(pathUtil.basename(linkPath), targetPath);
                    fakeFilesystem.insertDeep(linkPath, element);

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('SETSTAT', (reqid, path, attrs) => {
                    path = resolveFileName(path);

                    logMessage('SETSTAT', path, attrs);

                    const result = fakeFilesystem.find(path);
                    if (result === undefined) {
                        logMessage('File not found');
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    // Apply fields selectively — ssh2 may surface a default 'size: 0' when the
                    // client didn't send ACMODSIZE, and blindly Object.assigning would truncate
                    // the visible file size to 0. Only copy the fields we actually care about.
                    if (attrs.atime !== undefined) result.stat.atime = attrs.atime;
                    if (attrs.mtime !== undefined) result.stat.mtime = attrs.mtime;
                    // The type of a file never changes.
                    const typeBits = 0o170000;
                    if (attrs.mode !== undefined)
                        result.stat.mode = (attrs.mode & ~typeBits) | (result.stat.mode & typeBits);
                    if (attrs.uid !== undefined) result.stat.uid = attrs.uid;
                    if (attrs.gid !== undefined) result.stat.gid = attrs.gid;

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('FSETSTAT', (reqid, handle, attrs) => {
                    logMessage('FSETSTAT', handle, attrs);

                    const handleString = handle.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const handleObj = handles.get(handleString);
                    if (!handleObj) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const result = fakeFilesystem.find(handleObj.path);
                    if (result === undefined) {
                        logMessage('File not found').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    if (faults.failSetAttributes) {
                        logMessage('Fault: failing FSETSTAT');
                        return sftpStream.status(reqid, STATUS_CODE.PERMISSION_DENIED);
                    }

                    // ssh2 also hands over the fields the client did not send. The type of a file never changes.
                    const typeBits = 0o170000;
                    for (const name of ['atime', 'mtime', 'uid', 'gid'])
                        if (attrs[name] !== undefined)
                            result.stat[name] = attrs[name];
                    if (attrs.mode !== undefined)
                        result.stat.mode = (attrs.mode & ~typeBits) | (result.stat.mode & typeBits);

                    sftpStream.status(reqid, STATUS_CODE.OK);
                });

                sftpStream.on('FSTAT', (reqid, handle) => {
                    logMessage('FSTAT', handle);

                    const handleString = handle.toString('utf8');
                    if (!handles.has(handleString)) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }
                    const handleObj = handles.get(handleString);
                    if (!handleObj) {
                        logMessage('Invalid handle').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    const result = fakeFilesystem.find(handleObj.path);
                    if (result === undefined) {
                        logMessage('File not found').trace();
                        return sftpStream.status(reqid, STATUS_CODE.FAILURE);
                    }

                    sftpStream.attrs(reqid, result.stat);
                });

                sftpStream.on('LSTAT', (reqid, path) => {
                    path = resolveFileName(path);

                    logMessage('LSTAT', path);

                    if (faults.deniedStats.has(path)) {
                        logMessage('Fault: permission denied');
                        return sftpStream.status(reqid, STATUS_CODE.PERMISSION_DENIED);
                    }

                    const result = fakeFilesystem.find(path);
                    if (result === undefined) {
                        logMessage('File not found');
                        return sendMissing(sftpStream, reqid, path);
                    }

                    logMessage(result.stat);
                    sftpStream.attrs(reqid, result.stat);
                });
            });
        };
    });


    client.on('close', () => {
        clients.delete(client);
        logMessage('Client disconnected!');
    });

    // A client that leaves before it logged in resets the connection, which is no reason to end the server.
    client.on('error', (error) => {
        logMessage(`Client error: ${error}`);
    });
});

server.listen(port, '::', () => {
    const address = server.address();
    logMessage(`Listening on ${address.address}:${address.port}`);
    console.log(JSON.stringify({ port: server.address().port }));
})

server.on('error', (error) => {
    logMessage(`Server error: ${error}`);
    exit(1);
});

const cli = new CommandLineInterface(logMessage);

cli.on('macHome', () => {
    defaultPath = '/Users/test';
});
cli.on('realpathDotRelative', () => {
    realpathDotMode = 'relative';
});
cli.on('realpathDotEmpty', () => {
    realpathDotMode = 'empty';
});
cli.on('realpathDotFailure', () => {
    realpathDotMode = 'failure';
});
cli.on('removeHome', () => {
    fakeFilesystem.find('/home').removeChild('test');
});

const nullableBytes = (command) => (command.bytes === undefined || command.bytes === null) ? null : Number(command.bytes);
cli.on('failReadsAfter', (command) => {
    faults.failReadsAfter = nullableBytes(command);
    faults.bytesRead = 0;
});
cli.on('stallReadsAfter', (command) => {
    faults.stallReadsAfter = nullableBytes(command);
    faults.bytesRead = 0;
});
cli.on('capReads', (command) => {
    faults.capReads = nullableBytes(command);
});
cli.on('failWritesAfter', (command) => {
    faults.failWritesAfter = nullableBytes(command);
    faults.bytesWritten = 0;
});
cli.on('stallWritesAfter', (command) => {
    faults.stallWritesAfter = nullableBytes(command);
    faults.bytesWritten = 0;
});
cli.on('dropAfterBytes', (command) => {
    faults.dropAfterBytes = nullableBytes(command);
    faults.bytesRead = 0;
    faults.bytesWritten = 0;
});
cli.on('failRenames', (command) => {
    faults.failRenames = command.enabled !== false;
    faults.renamesBeforeFailure = command.after === undefined ? null : Number(command.after);
    faults.renamesFailing = command.count === undefined ? null : Number(command.count);
});
// Hard links answer permission denied, like a filesystem without them or Linux protected_hardlinks. 'unsupported' as
// status answers OP_UNSUPPORTED, like OpenSSH on a filesystem whose link() is ENOSYS.
cli.on('failHardlinks', (command) => {
    faults.failHardlinks = command.enabled !== false;
    faults.hardlinkFailureStatus = command.status === 'unsupported' ? STATUS_CODE.OP_UNSUPPORTED : null;
});
cli.on('failRemoves', (command) => {
    faults.failRemoves = command.enabled !== false;
});
cli.on('failCloses', (command) => {
    faults.failCloses = command.enabled !== false;
    faults.closesFailing = command.count === undefined ? null : Number(command.count);
});
cli.on('denyDirectory', (command) => {
    faults.deniedDirectories.add(command.path);
});
// LSTAT of the path answers permission denied.
cli.on('denyStat', (command) => {
    faults.deniedStats.add(command.path);
});
cli.on('leaveStatUnanswered', (command) => {
    faults.unansweredStats.add(command.path);
});
cli.on('endSftpChannelOnStat', (command) => {
    faults.endingStats.add(command.path);
});
cli.on('answerNoSuchPath', (command) => {
    faults.answerNoSuchPath = command.enabled !== false;
});
cli.on('resetRequestCounts', () => {
    requestCounts = {};
});
cli.on('requestCounts', () => requestCounts);
cli.on('openSftpSessions', () => openSftpSessions);
cli.on('openSessions', () => openSessions);
// Answers once count SFTP sessions are open, or with the number open after timeoutMs.
cli.on('waitForOpenSftpSessions', (command) => new Promise((resolve) => {
    const finish = () => {
        openSftpSessionsWatchers.delete(check);
        clearTimeout(timer);
        resolve(openSftpSessions);
    };
    const check = () => {
        if (openSftpSessions === command.count)
            finish();
    };
    const timer = setTimeout(finish, command.timeoutMs ?? 5000);
    openSftpSessionsWatchers.add(check);
    check();
}));
// Answers once a WRITE is left unanswered, or with the number left unanswered after timeoutMs.
cli.on('waitForUnansweredWrite', (command) => new Promise((resolve) => {
    const finish = () => {
        unansweredWritesWatchers.delete(check);
        clearTimeout(timer);
        resolve(unansweredWrites);
    };
    const check = () => {
        if (unansweredWrites > 0)
            finish();
    };
    const timer = setTimeout(finish, command.timeoutMs ?? 5000);
    unansweredWritesWatchers.add(check);
    check();
}));
// The server gets stuck at every request of that name from now on, without a name at none.
cli.on('holdRequests', (command) => {
    heldRequestName = command.name ?? null;
});
// Every channel that is stuck goes on, up to the next request that is held.
cli.on('releaseRequests', () => {
    for (const queue of [...heldQueues])
        queue.release();
});
// Answers with how often the server got stuck, once that is count times.
cli.on('waitForHeldRequests', (command) =>
    waitForRequestState(() => heldRequestCount >= command.count, () => heldRequestCount, command.timeoutMs));
// Answers with how many requests of that name were handled or held since the last resetRequestCounts, once they are count.
cli.on('waitForRequests', (command) => {
    const received = () => requestCounts[command.name] ?? 0;
    return waitForRequestState(() => received() >= command.count, received, command.timeoutMs);
});
cli.on('copies', () => copies);
cli.on('failCopiesAfter', (command) => {
    faults.copiesBeforeFailure = command.count ?? null;
});
cli.on('shortenCopies', () => {
    faults.shortenCopies = true;
});
cli.on('answerCopies', (command) => {
    faults.copyAnswer = command.with ?? null;
});
cli.on('failSetAttributes', () => {
    faults.failSetAttributes = true;
});
cli.on('refuseSftpRequestsAfter', (command) => {
    faults.sftpRequestsBeforeRefusal = command.count ?? null;
});
cli.on('refuseSessionsAfter', (command) => {
    faults.sessionsBeforeRefusal = command.count ?? null;
});
// The server answers no request for a session channel until releaseSessions.
cli.on('holdSessions', () => {
    heldSessions = [];
});
cli.on('releaseSessions', () => {
    const held = heldSessions ?? [];
    heldSessions = null;
    for (const open of held)
        open();
});
cli.on('endChannelAfterCloses', (command) => {
    closesBeforeEnd = command.count;
});
// Exchanges the keys of every connection, answers once that is done.
cli.on('exchangeKeys', () => Promise.all([...clients].map((client) => new Promise((resolve) => client.rekey(resolve)))));
cli.on('dropConnections', () => {
    for (const client of clients)
        client.end();
});
cli.on('modeAndTimeOf', (command) => {
    const entry = fakeFilesystem.find(command.path);
    return entry === undefined ? null : { mode: entry.stat.mode & 0o7777, mtime: entry.stat.mtime };
});
cli.on('lastOpenFlags', () => ({ flags: lastOpenFlags }));
cli.on('advertise', (command) => {
    advertisedExtensions[command.name] = command.data ?? '1';
});
// Inserts an entry under a raw name that may be invalid as a path segment, like '..' or 'a/b'.
/**
 * ssh2 writes names as UTF-8 strings, so a name whose bytes are no UTF-8 is listed under its ASCII placeholder of the
 * same length and its bytes are put into the NAME packet in place of the placeholder.
 */
function sendNames(sftpStream, reqid, entries) {
    const rawEntries = entries.filter((entry) => entry.rawName !== undefined);
    if (rawEntries.length === 0)
        return sftpStream.name(reqid, entries);
    const protocol = sftpStream._protocol;
    const chunks = [];
    sftpStream._protocol = { channelData: (_id, data) => chunks.push(Buffer.from(data)) };
    try {
        sftpStream.name(reqid, entries);
    } finally {
        sftpStream._protocol = protocol;
    }
    const packet = Buffer.concat(chunks);
    for (const entry of rawEntries) {
        const at = packet.indexOf(Buffer.from(entry.filename, 'latin1'));
        if (at >= 0)
            entry.rawName.copy(packet, at);
    }
    protocol.channelData(sftpStream.outgoing.id, packet);
}

cli.on('rawName', (command) => {
    const parent = fakeFilesystem.find(command.directory);
    if (parent === undefined || parent.type !== 'directory')
        return;
    // nameHex gives bytes that need not be UTF-8, they are listed through a placeholder of the same length.
    const rawName = command.nameHex === undefined ? undefined : Buffer.from(command.nameHex, 'hex');
    const name = rawName === undefined
        ? command.name
        : Array.from({ length: rawName.length }, () => String.fromCharCode(65 + Math.floor(Math.random() * 26))).join('');
    const node = command.type === 'directory'
        ? directory({ name }, [])
        : file(name, command.content ?? '');
    node.rawName = rawName;
    parent.insert(node);
});
cli.on('createFile', (command) => {
    const parent = fakeFilesystem.find(pathUtil.posix.dirname(command.path));
    if (parent === undefined || parent.type !== 'directory')
        return;
    const name = pathUtil.posix.basename(command.path);
    parent.removeChild(name);
    const content = command.size !== undefined
        ? Buffer.alloc(Number(command.size), command.fill ?? 'x')
        : (command.content ?? '');
    parent.insert(file(name, content, command.mode === undefined ? undefined : { mode: Number(command.mode) }));
});
cli.on('umask', (command) => {
    umask = Number(command.value);
});
cli.on('createDirectory', (command) => {
    const parent = fakeFilesystem.find(pathUtil.posix.dirname(command.path));
    if (parent === undefined || parent.type !== 'directory')
        return;
    const stat = command.mode === undefined ? undefined : { mode: Number(command.mode) };
    parent.insert(directory({ name: pathUtil.posix.basename(command.path), stat }, []));
});
cli.on('createSymlink', (command) => {
    const parent = fakeFilesystem.find(pathUtil.posix.dirname(command.path));
    if (parent === undefined || parent.type !== 'directory')
        return;
    parent.insert(symlink(pathUtil.posix.basename(command.path), command.target));
});

cli.on('exit', () => {
    logMessage('').end();
    server.close();
    // Exits even when a handle stays open, like stdin on Windows, which held every test until the kill timer.
    setTimeout(() => process.exit(0), 200).unref();
});