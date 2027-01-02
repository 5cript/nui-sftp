# System tests

Scripted tests that start the real application and check it from the outside. They are for local runs, not for CI.

```bash
npm run test:system
```

```bash
npm run test:system -- --filter "one home" application_start
```

`--help` lists the options. Everything the tests write is below `build/system-test` and stays there until the next
run.

## The application under test

The tests need a build with test injections: a release build whose frontend also carries the `data-test-*`
attributes the tests find elements and read state by. The CMake preset `release-test` configures it in
`build/clang_release_test`:

```bash
cmake --preset release-test
```

```bash
cmake --build --preset release-test
```

The application under test is whatever executable `--application` names. The npm script passes
`build/clang_release_test/bin/nui-sftp`, a later `--application` wins.

Every run begins with the pre test in `pre_test.test.ts`: it starts the application on an empty home, checks that it
is a build with test injections and stops it again, with the same suite, fixture and application code the tests use.
When it fails, no test is run.

### Test injections

`NUI_SFTP_TEST_INJECTIONS` is a CMake option, off by default, that the preset turns on. It defines the macro of the
same name for the backend and the frontend. `frontend/test_injections.hpp` builds on it:

```cpp
return div{
    TEST_ID("session")
    TEST_ATTRIBUTE("name", impl_->initialName)
    TEST_ATTRIBUTE("selected", impl_->isVisible)
    class_ = "terminal-session",
}(...);
```

- `TEST_ID("session")` renders `data-test-id="session"`, `TEST_ATTRIBUTE("name", value)` renders
  `data-test-name="..."`. The value is anything a Nui attribute takes, an `Observed` keeps the attribute current.
  An `Observed<bool>` renders the attribute while it is true and removes it while it is false.
- `TEST_ONLY(...)` keeps a declaration or statements that only feed a test attribute.
- The backend reports the platform in `NUI_SFTP_TEST_LOCAL_PLATFORM` ("windows" or "posix") to the frontend instead of
  its own. That shows the settings of Windows on Linux; local paths follow it too, so it suits tests of the settings
  only.
- Without the option the three macros expand to nothing, a normal build has no trace of them. For that the attribute macros
  bring their own comma: none follows them.

Tests address elements by these attributes, not by classes, so a change of the styles does not break them. Where
the markup comes from a component library (the options of a select, the tabs of the sessions), the tests use what
that library renders.

Node runs the TypeScript files as they are (Node 24 or newer), so running the tests needs no install and no compile
step. Node does not check the types. That is a separate step with TypeScript as a dev dependency of this directory:

```bash
npm --prefix system-test install
```

```bash
npm run test:system:typecheck
```

## Suite, fixture, test

```ts
class StartedApplication extends Fixture {
    application!: Application;

    override async setup(): Promise<void> {
        this.application = await this.startApplication({home: this.createHome()});
    }
}

new Suite("Application start").define((suite) => {
    suite.test(StartedApplication, "the DevTools port answers", async (fixture) => {
        const port = fixture.application.devToolsPort;
    });

    suite.test(Fixture, "two applications run at the same time on one home", async (fixture) => {
        const home = fixture.createHome();
        const first = await fixture.startApplication({home, name: "first"});
        const second = await fixture.startApplication({home, name: "second"});
    });
});
```

- A **suite** is a named group of tests. `setup()` runs once before its first test, `teardown()` once after its last.
- A **fixture** belongs to a suite. Each test gets an instance of its own: created, `setup()`, test body,
  `teardown()`. `fixture.suite` is the suite, typed when the fixture names its suite class (`Fixture<MySuite>`).
- A **test** always names its fixture class. A test that needs nothing names `Fixture` itself.
- Both `setup()` and `teardown()` do nothing until a subclass overrides them, there is no base call to remember.
  `teardown()` runs also when the setup or the test failed.

A test that runs into its timeout is not interrupted. `finish()` is what ends it: the start it waits for fails, and
neither the fixture nor an application or server of the test starts anything for it any more.

Every test starts from a clean slate: an empty directory, new empty homes, no running application or server. Homes,
applications and servers exist only on the fixture, a suite has none, so no test builds on what another one left
behind.
The state a test needs is created by its fixture or by the test itself.

| Fixture member | Purpose |
|---|---|
| `directory` | A directory of the test alone, empty at its setup. |
| `createHome(name?)` | An empty home directory, `HOME` and the XDG directories of an application point into it. |
| `createConfiguredHome(change, name?)` | A home with the configuration of a first start plus the changes of the test. |
| `startApplication(options)` | Starts an application, any number of them, also several on one home. |
| `startSshServer(options?)` | Starts an OpenSSH server in a docker container of its own. |
| `startFtpServer({kind})` | Starts an FTP server of the kind in a docker container of its own. |
| `startRelay(target, options?)` | Starts a relay in front of a server, to hold the server back or take it away. |
| `createIsolatedNetwork()` | Docker networks for servers that the host reaches only through a proxy. |
| `startProxyServer({kind, network})` | Starts a SOCKS5 or HTTP proxy in front of the servers of an isolated network. |
| `applications`, `sshServers`, `ftpServers`, `relays`, `proxyServers` | Everything the test started. |
| `stopEverything()` | Stops what still runs: the applications at the same time, then the relays, then the servers and proxies. |
| `refuseBrokenApplications()` | Throws when an application of the test broke, see below. The suite calls it after the test body. |
| `finish()` | Stops everything for good, removes the networks and refuses every further start, also of what the test started before. The suite calls it after `teardown()`. |

### A broken application fails its test

A test fails when one of its applications broke, also when the test itself looked at something else and found
nothing wrong:

- the frontend threw something that nothing caught, a crash of its WebAssembly code included,
- the renderer process of its page crashed,
- the application process ended with a crash signal.

`application.breakages` lists them over all starts of the application, the suite checks it after the test body. A
test that breaks an application on purpose takes them with `application.takeBreakages()`, which forgets them.
Once the renderer crashed, everything that waits for the page fails at once with that reason. A renderer that
segfaults is only seen once the system has taken its core dump, which can take a minute: until then the page just
does not answer, and the test runs into its timeout.

## What a test pins down

A test checks what it is about and nothing beside it, so that a change of something else does not break it:

- **Order** only where the order is the behaviour. Entries of a menu, a list or a tab area are there or not:
  `assertSameItems(actual, expected)` compares in any order, `assertLists(actual, items)` allows more entries.
- **Facts instead of sentences**: `assertMentions(text, "ftp_proxy", "socks4")`, `element.waitForMention(parts)` and
  `element.waitForAttributeMention(name, parts)` look for whole words, wherever a text says them. Name enough of them
  that a wrong text does not pass, and what must not be there: `assertMentionsNone(text, ...parts)`, `{without: parts}`.
- **No widths or colors of the style sheets.** `narrowUntilFolded()` finds the width at which a bar folds an item,
  `waitForVisible()` does not care how an element is laid out.
- **Relative counters**: read `loads()` before a change and wait for one more, instead of for a number.

Exact stays what has to be exact: file contents, stored configuration, how often something is asked, and passwords
that must not show up.

## Controlling the application

```ts
const {application} = fixture;

await application.settings.open();
await application.settings.isOpen();                      // true, as the frontend tracks it
await application.settings.close();

await application.sessionConfigurations.list();           // ["laptop", "workstation"]
await application.sessionConfigurations.select("workstation");
await application.sessionConfigurations.selected();       // "workstation"

await application.layouts.list();                         // [defaultLayout, "terminal"]
await application.layouts.select("terminal");
await application.layouts.selected();                     // "terminal"

const session = await application.connect();              // resolves once the session is open
await application.sessions.list();                        // every open session
await session.select();                                   // brings it to the front
await session.end();

const opening = await application.sessions.beginConnect(); // resolves once the session is in the page
await opening.waitUntilOpen();
```

| Part | Members |
|---|---|
| `application.settings` | `open()`, `close()`, `isOpen()`, `toggle(settingId)`: flips the switch of a setting, by the id the frontend addresses the setting by. `enter(settingId, value)`: types into its field, `choose(settingId, optionText)`: picks an option of its select, `addTag(settingId, tag)`: adds to its tags. `showInheritable()`, `showSession(name)`: shows the section of the option groups or of a session configuration. `fieldText()`, `choice()`, `tags()`, `tagsAreEditable()`, `isShown()`: what a setting shows, inherited values included. `proxyNotice(settingId, parts)`, `waitForNoProxyNotice(settingId)`: a notice below the proxy mode, by what it mentions. `deleteSession(name)`: deletes a session configuration and confirms it |
| `application.sessionConfigurations` | `list()`, `selected()`, `select(name)`: the servers and local shells of the settings, as the toolbar offers them. `loads()`, `waitForLoads(count)`: how often the toolbar loaded them, once after the start and once more after every change of the settings |
| `application.layouts` | `list()`, `selected()`, `select(name)`: the saved layouts of the type of the selected session configuration, as the toolbar offers them. `defaultLayout` is the name of the one that is always there |
| `application.connect()` | Connects to the selected session configuration with the toolbar, resolves the `Session` |
| `application.sessions` | `list()`, `connect()`, `beginConnect()`: like `connect()`, but it resolves the session while it still opens. `waitForDocumentCount(count)`: how many documents the editor holds, in all sessions |
| `Session` | `id`, `name`, `title()`, `waitForTitle(title)`, `state()`, `waitUntilOpen()`, `exists()`, `isSelected()`, `select()`, `end()`, `requestEnd()`: clicks the end button only, which asks first about unsaved documents, `requestCloseWithTab()`: the same with the × of its tab, `endButton`: the toolbar's end button, `waitUntilGone()` and the panels below |
| `Session`, connection lost | `isConnectionLost()`, `waitForConnectionLoss()`, `reconnect()`: starts the reconnect with the button of the dialog, `cancelReconnect()` |
| `application.waitForOutput(text)` | Waits until the process wrote the text. Its output carries the log of the backend and the frontend, so this is a point in time that a test cannot see in the page. |
| `application.requestClose()` | Closes the window through CDP `Page.close`, which asks about unsaved documents first. Unlike the close button, the page's `beforeunload` and `pagehide` already ran then. `waitForExit()` resolves the exit code once the application ended. |
| `application.exitThrough(action)` | Runs an action that ends the application, such as the last answer of the close confirm (`confirmDialog(application).pressWithoutWaiting(button)`), and resolves the exit code. The page may go away before it answered the action. |
| `saveProgressDialog(application)` | The dialog the window's close shows while saves are under way or operations are aborted: `waitUntilOpen()`, `waitUntilClosed()`, `documents()`: name, bytes sent and whether done of each saving document, `waitForSentPast(name, bytes)`, `waitUntilAbortDone()`, `attention()`: changes each time a close request draws the eye to it (the confirm dialog has one too), `quitWithoutWaiting()`: asks first in the confirm dialog, `backToTheApp()` |
| `application.breakages` | What broke in the application without anyone asking for it, see above. |
| `application.page` | The page itself, for what the parts do not cover yet: `evaluate()`, `waitFor()`, `byTestId()`, `element()` |

A session is open once its login is through and its panels are there, `connect()` resolves then. The tab of a
session on a server gets its title a moment later, `waitForTitle()` waits for it. Before its click `connect()` waits
until no session is on its way, such as one that opens with the start, so the session it resolves is its own.

A session hands out its panels. An accessor waits until the session is open and resolves `null` when the session
has no such panel, a local shell for example has no operation queue:

| Accessor | Resolves |
|---|---|
| `session.terminals()` | `Terminal[]`, each with its `channelId` |
| `session.fileGrid()` | `FileGrid \| null` |
| `session.operationQueue()` | `OperationQueue \| null` |
| `session.fileTracking()` | `FileTracking \| null` |
| `session.commandHistory()` | `CommandHistory \| null` |
| `session.commandSnippets()` | `CommandSnippets \| null` |

So far a panel says little more than that it is there, with `session`, its root `element` and `tab()`, its dock tab.
They are the places for what tests need next. Take a terminal's tab from `tab()`, not by its label: the application
renames it after the process that runs in it.

A session is open before it has everything it asks its server for. `session.terminals()` waits for the channels of
the terminals, `fileGrid.waitForRemoteListing()` until the remote side of the file explorer shows a listing, the
first one being that of the home directory. A test that takes the server away waits for both first, or a request of
the opening session fails and its error dialog decides the test.

Actions are real mouse clicks on the page: a click waits until its element is visible, enabled, not covered and no
longer moving, which includes the end of the animations that run on it or around it. When the element moves in the last
moment, so that the press would land beside it, the application does not see that press and the click is aimed again.
State is read from the test attributes. An action or wait that runs into its timeout (5 s, 15 s for a
connect and for the end of a session) names the dialogs that are open, which usually explains it.

Every application has its own page, so a test controls any number of applications side by side.

## Configuration of a home

A new home has no configuration. An application writes it with its defaults on its first start, and it also shows
its tour then, which covers the page. `createConfiguredHome()` gives a new home that configuration with the changes
of the test. The first start behind it runs once per test file, on a home of its own in the directory of the test
that asks first:

```ts
const home = await fixture.createConfiguredHome((configuration, home) => {
    skipOnboarding(configuration);
    configuration.sessions["workstation"] = shellSession();
    configuration.sessions["test server"] = sshSession(home, server);
});
await trustHostKeys(home, server);
```

| Helper | Purpose |
|---|---|
| `home.readConfiguration()`, `home.editConfiguration(change)`, `home.writeConfiguration(configuration)` | The configuration file as JSON, to change while no application runs on the home. |
| `skipOnboarding(configuration)` | No tour of the first start. |
| `shellSession(options?)` | A local shell, the cheapest session: it needs no server. |
| `ftpSession(server)` | A session on an FTP server of the test over plain FTP, as its user. It asks for the password at each connect: `answerPasswordPrompt(application, server.password)` between `sessions.beginConnect()` and `session.waitUntilOpen()`. A connect that asks for several passwords, such as one through a proxy with a user, names the prompt it means: `answerPasswordPrompt(application, password, {about: "The proxy receives it unencrypted"})`. |
| `sshSession(home, server, address?)` | A session on an SSH server of the test with its key pair. Its SSH directory is `.ssh` of the home, which holds its known hosts. `address` is where it connects to instead of the server itself, a relay for example. |
| `terminalLayout()` | A saved layout for `configuration.sessionLayouts.ssh`, `.shell` or `.ftp`: the terminal alone. |
| `trustHostKeys(home, server, address?)` | Writes the host keys of the server into the known hosts of the home. Without it the application asks about the key. Known hosts go by the address, so a session through a relay needs the relay here as well. |

The builders write entries in the complete form the application writes itself. An entry that lacks a field makes
the application add the default and tell the user about it in a dialog.

## SSH server

```ts
const server = await fixture.startSshServer();
// server.host, server.port, server.user, server.password, server.privateKeyFile, server.publicKeyFile
// await server.knownHostsLines()          also knownHostsLines(relay) for the address of a relay
```

`startSshServer({loginScript: "yes printing"})` gives the user shell commands that each of its login shells runs
first, so the terminal of a session shows their output. A command that is run over SSH and the file transfer do not
run them.

`server.makeFileTransferSwitchable()` lets `server.switchFileTransfer(false)` refuse file transfer to the logins that
follow, like a server without an SFTP server. The terminal still works, `switchFileTransfer(true)` offers it again.

Each call starts a new container from the image in `containers/openssh` (Alpine with OpenSSH and its sftp-server),
which takes about 0.8 s. The container makes its host key at its start and publishes its port on a free port of
`127.0.0.1`. The server accepts the password and a key pair that is made for the test in its directory. A stopped
server is removed with everything on it. This needs `docker` and `ssh-keygen` on the machine. The image is built on
first use, the first build pulls `alpine:3.24`.

Containers carry the label `nui-sftp-system-test`. None should be left after a run, also not after Ctrl+C:

```bash
docker ps --all --filter label=nui-sftp-system-test
```

Both kinds of server share the files of their user, written and read in the container as that user:

```ts
await server.writeFile(`${server.homeDirectory}/notes.txt`, "text\n");
await server.readFile(`${server.homeDirectory}/notes.txt`);   // a Buffer
await server.changeMode(`${server.homeDirectory}/notes.txt`, "444");
await server.removeFile(`${server.homeDirectory}/notes.txt`);
```

## FTP servers

```ts
const server = await fixture.startFtpServer({kind: "vsftpd"});
// server.host, server.port, server.user, server.password, server.kind
```

| Kind | Image | What it offers |
|---|---|---|
| `vsftpd` | `containers/vsftpd` | SIZE but no MLST: saves are checked through SIZE and the listing. |
| `proftpd` | `containers/proftpd` | MLST and SIZE. |
| `pyftpdlib` | `containers/pyftpdlib` | Neither MLST nor SIZE: the application tells the user at the connect, and saves replace the file without a check. |

Plain FTP only, user `test` with password `test`, a login starts in `/home/test`. The container is reached at its own
address on the docker bridge, not through a published port: the passive data connections go to ports the server
picks. That works where the host reaches the bridge, as on Linux. The images are built on first use from
`alpine:3.24`.

## Relay

A relay is an address of its own in front of a server of the test. It passes everything on until the test says
otherwise, so the test decides when the server does not answer, answers late or goes away:

```ts
const server = await fixture.startSshServer();
const relay = await fixture.startRelay(server);
// in the configuration: sshSession(home, server, relay), then trustHostKeys(home, server, relay)

relay.hold();                                  // nothing gets through, what arrives is kept
const session = await application.sessions.beginConnect();
await relay.waitForConnections(1);             // the connect of the backend waits for the server now
relay.release();                               // ... the server answers after all
relay.drop();                                  // ... or it goes away: every connection ends
```

| Member | Purpose |
|---|---|
| `host`, `port` | Where to connect to instead of the server. |
| `hold()`, `release()` | Keeps back everything in both directions, connections are still taken. `release()` lets it through in its order. |
| `drop()` | Ends every connection with what was kept for it. The relay keeps listening. |
| `connectionCount`, `openConnectionCount` | The connections it took since its start, and those that whoever connected still holds. |
| `waitForConnections(count)`, `waitForNoOpenConnection()` | Points in time of the backend that the page does not show: its connect is under way, it let go of the server. |

The relay runs in the test process and needs nothing but Node.

## Isolated network and proxies

A server on an isolated network is reached only through the proxies of that network, so a test that connects to it
can only pass by going through a proxy:

```ts
const network = await fixture.createIsolatedNetwork();
const server = await fixture.startSshServer({network});        // also startFtpServer({kind, network})
// server.hostName: the name the proxies look up, the host cannot
// server.host, server.port: its address on the network, which only the proxies reach
// await server.knownHostsLines()    lines for server.hostName, the keys read in the container
const proxy = await fixture.startProxyServer({kind: "socks5", network, login: true});
// proxy.host, proxy.port on 127.0.0.1, proxy.user and proxy.password (what a login needs)
```

A session that connects by the host name trusts the keys under that name:
`trustHostKeys(home, server, {host: server.hostName, port: server.port})`. Without the address the lines name the
server's address on the network. The host name is the server's name as a DNS label; the fixture refuses two names
that would give the same one.

`createIsolatedNetwork()` makes two docker networks. The servers are on an internal one whose bridge has no address
of the host (`com.docker.network.bridge.inhibit_ipv4`), so the host has no route of its own to them and sends its
packets for them to its default gateway: a plain `--internal` network is still reached from the host on Linux. Each
server checks at its start that a connection from the host to its address does not complete within 250 ms, and fails
the start when it does. A refusal from somewhere on the way counts as not reached: the server listens at that moment,
so a real path to it would complete. Whether it greets is asked inside its container.
A proxy is on both networks and publishes its port on `127.0.0.1` from the second one. The networks carry the label
`nui-sftp-system-test` and are removed after the test:

```bash
docker network ls --filter label=nui-sftp-system-test
```

| Kind | Image | What it does |
|---|---|---|
| `socks5` | `containers/dante` | Dante. Name lookups by the proxy and addresses both work. |
| `http` | `containers/squid` | Squid. Only tunnels (CONNECT), only to the ports 21, 22, 990, 2121 and the passive range 30000 to 30999. |

`login: true` lets only a client through that logs in as `proxyuser` with `proxypass` (SOCKS5 user and password,
HTTP Basic), without it every client gets through. Both refuse a tunnel to port 9 (`refusedPort`): Dante with reply
2, Squid with 403. Each proxy leaves a server by the network that routes to it, so the control and data connections
of one FTP session come from the same address, which vsftpd requires. Squid writes the tunnels it opened to
`/var/log/squid/access.log` in its container, Dante to its output. The file helpers of a server (`writeFile`, `run`
and the others) are for the SSH and FTP servers: the proxies' images have no home for their login user.

A relay in front of a proxy (`startRelay(proxy)`) counts the connections that go through it, and `drop()` takes the
server away from a session behind it. The session or the environment variable names the relay then.

## Files

| File | Content |
|---|---|
| `run.ts` | Command line of `npm run test:system`, runs the pre test, then hands the test files to `node:test`. |
| `pre_test.test.ts` | The pre test: can the application be started and tested at all. |
| `framework/suite.ts`, `fixture.ts` | The classes above. |
| `framework/application.ts` | One running application: start, stop, restart, output, and its parts. |
| `framework/application_options.ts` | Options of a start and their defaults. |
| `framework/controls/settings.ts` | The settings overlay. |
| `framework/controls/option_groups.ts` | The named groups of one kind of options in the open settings. |
| `framework/controls/session_configurations.ts` | The session configurations in the toolbar. |
| `framework/controls/layouts.ts` | The layouts in the toolbar. |
| `framework/controls/sessions.ts` | The open sessions and one session. |
| `framework/controls/session_components.ts` | The panels of a session. |
| `framework/page.ts`, `page_toolkit.js` | The page of an application: run code, wait, click. The toolkit is the part that runs inside the page. |
| `framework/devtools_connection.ts` | The DevTools protocol connection below the page. |
| `framework/home.ts` | The throwaway home directory and its configuration file. |
| `framework/configuration.ts` | Entries for the configuration: sessions, layouts, onboarding, known hosts. |
| `framework/container_server.ts` | What every server in a container has: start, stop, the files of its user. |
| `framework/ssh_server.ts` | The OpenSSH server of a test. |
| `framework/ftp_server.ts` | The FTP servers of a test. |
| `framework/relay.ts` | The relay in front of a server. |
| `framework/network.ts` | The isolated network and the check that the host does not reach its servers. |
| `framework/proxy_server.ts` | The SOCKS5 and HTTP proxies of a test. |
| `framework/container.ts` | A docker container with one published port, or reached at its own address, on the default network or on given ones. |
| `framework/process_exit.ts` | Ends applications and containers when the test process ends. |
| `containers/openssh/` | Dockerfile, `sshd_config` and start script of the SSH server image. |
| `containers/vsftpd/`, `proftpd/`, `pyftpdlib/` | Dockerfiles and configurations of the FTP server images. |
| `containers/dante/`, `squid/` | Dockerfiles and configurations of the proxy images. |
| `tests/*.test.ts` | The tests. |

## Not there yet

- What the panels of a session can do: typing into a terminal, the files of the file grid, the operations of the
  queue, and so on.
- Screenshots, the host key dialog.
- Bringing a panel of a session to the front.
- Recording and mocking RPC calls.
- A report.
- Windows and macOS: the start of the application is written for Linux.
