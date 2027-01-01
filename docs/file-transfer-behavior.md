# File transfer behavior

How nui-sftp transfers files, and where the protocols make it behave differently.

## Uploads

### Safe mode

The default. A file is written to `<name>.filepart` next to its destination and renamed into place once complete, so
nobody sees a half written file and a failed upload leaves the destination as it was. An interrupted upload continues
its `.filepart` file later.

An FTP upload that sent fewer bytes than its file has fails, even where the server would have taken it. Its `.filepart`
file is removed instead of continued, since nobody knows which bytes it lacks.

The destination is checked when the file is moved into place: an existing file is only replaced when overwriting
was allowed. A file larger than 4 KiB that may not overwrite is checked before the upload too, so it is not sent for
nothing. A smaller one is not: sending it costs less than checking every file, as long as existing destinations are
rare. Then the rename refuses it and its `.filepart` file is removed.

### Unsafe fast mode

Files below 1 MiB go straight to their destination: no `.filepart` file, no rename, no checks before or after. A file
that fails or is stopped is removed, a file it overwrote is lost. A destination that may not be overwritten is still
refused: SFTP refuses it when creating the file, FTP checks once before. File Tracking always uploads in the safe
mode.

### How the destination is checked

| Protocol | Check |
|---|---|
| SFTP | `lstat` of the path |
| FTP, server lists `MLST` in `FEAT` | `MLST` of the path |
| FTP, server lists `SIZE` but not `MLST` | `SIZE` and `MDTM` for a file, else `CWD` for a directory |
| FTP, server lists neither | none, see below |

Each check is one to three commands, none of them lists the directory. The `.filepart` file and the destination
right before the rename are looked up as files only, which is `SIZE` alone unless the server denies it: only a file can
be continued, and a file renamed onto a directory fails by itself.

FTP has no command that reliably tells whether a path exists:

- On many servers `MLST`, `SIZE` and `CWD` follow symbolic links (seen on proftpd, pyftpdlib and vsftpd; pure-ftpd's
  `MLST` shows links as links). A link then counts as what it points to.
- A dangling link, or a path the server cannot reach, counts as free, unless the server denies its `SIZE`, see below. A
  safe upload replaces such a link, an unsafe fast upload writes through it.
- Without `MLST` a special file (FIFO, socket, device) counts as free too: `SIZE` and `CWD` both refuse it.
- Without `MLST` a symbolic link to a directory that appears at the destination during an upload is replaced by the
  rename: the lookup right before it asks for a file only.

A command that fails for now (a `4yz` reply) tells nothing of the path: the upload fails, the path does not count as
free.

#### When the server denies `SIZE`

Without `MLST`, a `SIZE` refused with "permission denied" does not mean that the path is free: IIS answers like that for
every directory and for a file that may not be read. `CWD` then decides. A directory it enters exists, a path it calls
missing is free. With any other refusal the check fails with "permission denied", and so does an upload that may not
replace a file. This also stops uploads that would do no harm:

- that create missing directories, into a folder that may be written but not read at all (seen on IIS): the lookup of
  that folder fails;
- of every new file or directory to a server that has `SIZE` switched off but still lists it in `FEAT`, and
  whose `CWD` does not say that a path is missing (vsftpd with `cmds_denied=SIZE`).

Only the listing of the directory would tell more, and nui-sftp does not ask for one per file.

### FTP servers without `MLST` and `SIZE`

No command checks for a single existing file there, only the listing of its whole directory would, once per
uploaded file. nui-sftp does not do that. The server tells this in its `FEAT` reply at login. Uploads to such a
server:

- fail in the safe mode with `CannotCheckDestination`, a folder upload once for the whole folder;
- work in the unsafe fast mode at any size, replacing existing files without asking.

File Tracking uploads are always safe, so they fail on such servers. Directories an upload creates are still looked
up there, in the listing of their parent.

## Downloads

A downloaded file gets the modification time of its source. FTP's `LIST` and `STAT` round it to the minute or the
day, so a download takes the exact time the server tells after the transfer (`MDTM`, `MLST`, or `fstat` over SFTP),
which it asks for the permissions anyway; a download that keeps no permissions asks for the time alone when its listed
time is rounded. A sync plan and a download of several files carry how exact the scan or the listing told each time,
so their downloads ask the same way. The unsafe fast mode skips that round trip where the listing showed the
permissions and keeps the listed time. File Tracking relies on the exact time: it is what the server had when the copy
was made, unless the file changed while it was read.

## Copies and moves within the server

Cut, Copy, Paste and a drop work on the remote side of an SFTP session too, also between two columns that both show the
server. The content does not pass through this computer. FTP sessions do not offer this.

### What the server needs

| Action | Needs | Without it |
|---|---|---|
| Move on one file system | nothing, it is a rename | |
| Copy | the SFTP extension `copy-data` | Paste and "Copy to Other Side" are disabled and say why, a drop only moves |
| Move to another file system of the server | `copy-data`, to copy and then remove the source | fails and says why |

The server lists its extensions when the session opens, nothing is remembered per host. Copied items can always be
pasted on the local side, as a download.

A copy opens another SFTP channel on the same connection. A server that limits its channels (`MaxSessions` in OpenSSH)
has to allow one more.

Checked servers:

| Server | Copies |
|---|---|
| OpenSSH 10.3 (Linux), 10.0 (Windows) | yes |
| OpenSSH 8.9 | no, the extension came with 9.0 |
| AsyncSSH 2.25 | yes |
| ProFTPD 1.3.8 with `mod_sftp` | no, but its rename moves a single file to another file system |

An administrator can switch the extension off, in OpenSSH with `sftp-server -P copy-data`.

### Copy

- Everything is scanned first, then up to 64 files are copied at once.
- A file is copied to `.nui-sftp-copy-<random>-<number>.filepart` next to its destination, its size is compared, then it
  is renamed into place. A failure or a cancel leaves no half file under the real name. The ending is the
  "Temporary File Suffix" of the upload options.
- An existing file is only replaced, and an existing directory only merged, when that was allowed. A file and a
  directory never replace each other.
- A copy pasted where it comes from gets a free name: `name (copy).ext`.
- Links are copied as links and never followed. Pipes, sockets and devices are not copied, they are listed as failed.
- Files keep their permissions and modification time, but not setuid and setgid. Directories keep their permissions and
  get a new modification time.
- Owner, group, extended attributes and hard links are not kept. A copy that is part of a move keeps owner and group
  where the server allows it.
- What fails is listed on the card, the rest goes on. A lost connection ends the whole copy.

### Move

- A directory whose destination is free is renamed as a whole. One that is merged is gone through, each file in it is
  renamed.
- SFTP reports a rename between two file systems only as a general failure. After one the item is copied. Its sources
  are removed at the end, and only when everything in it arrived and neither source nor copy changed meanwhile.
- After a failure nothing is deleted to undo the move. When one file of a directory could not be copied, the originals
  of the whole directory stay, so the files that were copied are at both places. The card lists what failed.
- The home directory, the directories above it and the root are not moved.

A copy or move is not continued after a lost connection, its card says so. Started again, a move goes on with what is
still at its source. A copy starts from the beginning and asks before it replaces what has arrived.

## Operations on the same files

Two transfers to the same file run one after the other, also from two tabs. The second one waits, its card is yellow and
names what it waits for. A single file or an archive then replaces what the first one wrote. When the first one failed
or was cancelled, it only replaces a file of somebody else if overwriting was allowed.

In a folder transfer, and in a copy or move within the server, only the one file waits and the others go on. It replaces
what is there only if overwriting was allowed, otherwise it is listed as failed.

A delete or a move waits for every earlier operation on the same files, and every later one waits for it, those of other
tabs included. A copy also waits for what is still written to its source.

A delete of the source keeps waiting when the operation before it did not get everything done, also when that one was
cancelled: the source may be the only complete copy. Cancel the delete and ask for it again. A delete of the destination
goes on.

Two ways to the same file are not noticed: through a link, in other upper and lower case, or in sessions with another
user, protocol, proxy or name for the same server.

## Transfer rate limit

A session can limit how fast it downloads and how fast it uploads, each with a rate of its own between 10 KB/s and
2 GB/s, counted in 1024 bytes like the speeds on the cards. All transfers of the session share a limit: two parallel
downloads at a limit of 2 MB/s move 2 MB/s together, each takes its turns in the order it asked for them. Other
sessions are not held back.

The button next to Cancel All shows the limit and opens its editor. A change applies at once, to running transfers
too, and is saved with the server, so the next session to it starts with the same limit. The switch turns the limit
off and keeps the rates. A direct connect has no saved server and keeps the limit for its session alone. The settings
hold the same values in KiB/s, per server and as the default of all servers.

What counts is file content. Commands and listings, the overhead of SSH and TLS, and the headers and padding of an
archive upload do not count, so the traffic on the wire is slightly above the limit. A copy within the server is not
limited, its content does not pass the connection.

- SFTP: a transfer asks for, or sends, as much content as its turn permits and rests until the next one.
- FTP: a download reads its data connection as far as its turn permits, which makes the server send slower. An upload
  writes in the pieces its turns permit.
- Small files and archives move with blocking calls, each call moves the piece its turn permits.
- A direction that moved nothing for a while may move a quarter second of content at once.
- The limit reaches the backend when the operation queue of a session opens. A transfer the session continues before
  that runs without it until then.

## File names on FTP servers

FTP names files in bytes. UTF-8 is the default; a session can name another character set (Windows-125x, ISO-8859-x,
Shift-JIS), then names are converted in both directions:

- In Windows-1258 a Vietnamese letter that is stored as a letter and a tone mark shows as the one letter that is typed.
- A byte that is no character of the set shows as a replacement character, and the file cannot be used. Files whose
  names look the same because of that are all listed.
- A name with a character the set lacks is refused before anything is sent.
- The byte 0xFF, "я" in Windows-1251, is Telnet's escape character. proftpd and IIS want it doubled, vsftpd and
  pure-ftpd take both bytes as the name. The login finds out with a `NOOP` behind a Telnet Data Mark, which only a
  server that reads Telnet accepts. When it stays unanswered for a second, a `PWD` follows: a server that ignores the
  `NOOP` answers that one. Character sets without a letter at 0xFF skip this. In replies only vsftpd doubles 0xFF. The
  first `PWD` reply with "яя" is checked: the client enters that path with `CWD`. The name has a single "я" when that
  fails, or when the next `PWD` shows the letters doubled again.
- IIS uses the system code page of its Windows for a session that names a character set, and sends "?" for characters
  that page lacks. FileZilla Server knows UTF-8 only: with another character set just ASCII names work there.
- User name and password are sent as they are.

## FTP on IIS

IIS, the FTP server of Windows, differs from other servers in a few more ways than its names and times.

### Partial uploads

IIS usually deletes the partial file of an upload over plain FTP that is cancelled or loses its connection, also when
the cancel was to keep it. Continue then starts from the beginning. The site setting `keepPartialUploads` keeps such
files.

Over TLS the partial file mostly stays, with or without that setting, but up to 16 KiB at its end can be bytes that were
never sent. Before it continues an upload, nui-sftp compares the last 64 KiB of the partial file with the source and
starts over when they differ. The finished file is right either way.

### Links

IIS lists a link to a directory, symbolic link or junction, as a plain directory. Only an attempt to remove it tells
them apart, so on a server that says it is Windows:

- A recursive delete tries to remove each directory before it opens it. A link goes and its target keeps its files. A
  directory that IIS refuses to remove keeps its content and is listed as failed. Links and empty directories are gone
  while the card still scans, so a cancel does not bring them back.
- A sync that deletes a directory does the same. When the link itself stays, its target counts as content of the synced
  directory, and files in it can be replaced and deleted.
- File Tracking does not check for links. Through one it deletes only files it uploaded there itself.

Links to files are listed as empty files.

### IIS on a client version of Windows

Client versions like Windows 11 serve two downloads over plain FTP at a time, for all sites together. Further ones wait
until one ends, and fail when that takes longer than the "Transfer Stall Timeout" of the session, 30 seconds by default.
Downloads over TLS and Windows Server do not have this limit.

## Sync

A sync compares the files of both sides by size and modification time. Times compare at the coarser precision of
both sides: FTP's `LIST` shows minutes, or only the day for files older than about six months, so a file differs only
when its minute or day does.

`LIST` names no time zone: vsftpd and proftpd print UTC, pure-ftpd and IIS their local time. The client finds the
offset with the first listing that has files with a time of day: it asks `MDTM`, which is UTC, for the newest and the
oldest of them and takes the difference. The offset is then used for every listing of the session, until one of its
connections is lost. Where this cannot be right for every file:

- Without `MDTM`, or when it is refused for the files of ten listings, the times are read as UTC.
- A proftpd set to local time lists each file with the summer time of its own date. Recent files are right, those from
  the other half of the year are an hour off.
- A vsftpd set to local time (`use_localtime`) tells it for `MDTM` too, its times stay off by the time zone offset.
- Dates without a time of day stay the day of the server.

### Unchanged since the compare

A sync, and File Tracking, only replace a destination that is still what they last saw: the same type, size and
modification time. They check this before the upload and again before the rename, with the same commands as
above.

- Times are compared at the coarser precision of both sides, as above.
- Over FTP the whole directory is listed only when the commands disagree with the compare in a way they may cause
  themselves: only the time differs and one side came from a listing (its time may be local, `MLST` and `MDTM` are
  UTC), or the compare saw a symbolic link that the commands followed.
- Where the commands show a symbolic link as one (pure-ftpd), the directory is listed too: only a listing tells where
  a link points to.
