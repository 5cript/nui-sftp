import assert from "node:assert/strict";
import {answerPasswordPrompt, Fixture, ftpSession, skipOnboarding, Suite} from "../framework/index.ts";
import type {Application, FileGrid, FtpServer, FtpServerKind, Home} from "../framework/index.ts";

const sessionName = "test server";
const fileName = "моя.txt";
const savedName = "яяы.txt";

/** A name in Windows-1251 as printf of a shell takes it: 0xFF is "я", Telnet's escape byte. */
const fileNameBytes = "\\354\\356\\377.txt";
const savedNameBytes = "\\377\\377\\373.txt";

/** vsftpd reports the first directory with the name of the second one. Both have a file of the same name. */
const directoryName = "моя";
const directoryBytes = "\\354\\356\\377";
const confusableDirectoryBytes = "\\354\\356\\377\\377";
const nestedName = "nested.txt";

/** Connected to an FTP server that has a file named in Windows-1251, as the session says. */
function connectedToLegacyServer(kind: FtpServerKind) {
    return class extends Fixture {
        server!: FtpServer;
        application!: Application;
        fileGrid!: FileGrid;

        override async setup(): Promise<void> {
            this.server = await this.startFtpServer({kind});
            await this.server.run(["sh", "-c", `cd "$1" && printf 'content\\n' > "$(printf '${fileNameBytes}')"`, "sh", this.server.homeDirectory]);
            for (const [bytes, content] of [[directoryBytes, "nested"], [confusableDirectoryBytes, "other"]])
                await this.server.run(["sh", "-c", `cd "$1" && d="$(printf '${bytes}')" && mkdir -m 777 "$d" && printf '${content}\\n' > "$d/${nestedName}" && chmod 666 "$d/${nestedName}"`, "sh", this.server.homeDirectory]);
            const home = await this.createConfiguredHome((configuration) => {
                skipOnboarding(configuration);
                const session = ftpSession(this.server);
                configuration.sessions[sessionName] = {
                    ...session,
                    engine: {...session.engine, fileNameCharacterSet: "Windows1251"},
                };
            });
            this.application = await this.startApplication({home});
            const session = await this.application.sessions.beginConnect();
            await answerPasswordPrompt(this.application, this.server.password);
            await session.waitUntilOpen();
            this.fileGrid = (await session.fileGrid())!;
            await this.fileGrid.waitForRemoteListing();
        }

        /** The content of the file with the name in Windows-1251 on the server. */
        async read(nameBytes: string): Promise<string> {
            const content = await this.server.run(["sh", "-c", `cat "$1/$(printf '${nameBytes}')"`, "sh", this.server.homeDirectory]);
            return content.toString();
        }
    };
}

const characterSetSetting = "setting-session-ftpSessionOptions-fileNameCharacterSet";

/** An application with a session on an FTP server that is never connected. */
class ApplicationWithFtpSession extends Fixture {
    home!: Home;
    application!: Application;

    override async setup(): Promise<void> {
        const server = await this.startFtpServer({kind: "vsftpd"});
        this.home = await this.createConfiguredHome((configuration) => {
            skipOnboarding(configuration);
            configuration.sessions[sessionName] = ftpSession(server);
        });
        this.application = await this.startApplication({home: this.home});
    }
}

new Suite("File name character set").define((suite) => {
    suite.test(ApplicationWithFtpSession, "the character set chosen in the settings is saved with the session", async (fixture) => {
        const {settings, sessionConfigurations} = fixture.application;
        await settings.open();
        const loads = await sessionConfigurations.loads();
        await settings.showSession(sessionName);
        await settings.choose(characterSetSetting, "Windows-1251 (Cyrillic)");
        await sessionConfigurations.waitForLoads(loads + 1);
        await settings.close();
        const engine = fixture.home.readConfiguration().sessions[sessionName].engine as Record<string, unknown>;
        assert.equal(engine.fileNameCharacterSet, "Windows1251");
    });

    for (const kind of ["vsftpd", "proftpd"] as const) {
        suite.test(connectedToLegacyServer(kind), `${kind}: a file named in Windows-1251 opens, saves and is saved under another name`, async (fixture) => {
            const {homeDirectory, user, host} = fixture.server;
            await fixture.fileGrid.remoteItem(fileName).waitForCount(1);
            const captionOf = (name: string) => `${user}@${host}:${homeDirectory}/${name}`;

            const document = await fixture.fileGrid.openRemoteInEditor(homeDirectory, fileName, captionOf(fileName));
            await document.waitUntilOpen();
            await document.typeAtEnd("typed");
            await document.pressSave();
            await document.waitForDirty(false);
            assert.equal(await fixture.read(fileNameBytes), "content\ntyped");

            await document.pressSaveAs();
            await document.enterSaveAsPath(savedName);
            await fixture.fileGrid.remoteItem(savedName).waitForCount(1);
            assert.equal(await fixture.read(savedNameBytes), "content\ntyped");
        });

        suite.test(connectedToLegacyServer(kind), `${kind}: a file in a directory that ends in "я" is the one that opens and saves`, async (fixture) => {
            const {homeDirectory, user, host} = fixture.server;
            const directory = `${homeDirectory}/${directoryName}`;
            await fixture.fileGrid.doubleClickRemote(directoryName);
            await fixture.fileGrid.remoteItem(nestedName).waitForCount(1);

            const document = await fixture.fileGrid.openRemoteInEditor(directory, nestedName, `${user}@${host}:${directory}/${nestedName}`);
            await document.waitUntilOpen();
            await document.typeAtEnd("typed");
            await document.pressSave();
            await document.waitForDirty(false);
            assert.equal(await fixture.read(`${directoryBytes}/${nestedName}`), "nested\ntyped");
            assert.equal(await fixture.read(`${confusableDirectoryBytes}/${nestedName}`), "other\n");
        });
    }
});
