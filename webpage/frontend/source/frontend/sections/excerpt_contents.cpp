#include <frontend/sections/excerpt_contents.hpp>

namespace NuiSftpPage::Sections
{
    ExcerptSectionContent synchronizationContent()
    {
        return {
            .id = "synchronization",
            .title = "Synchronization",
            .paragraphs =
                {"A local and a remote folder are compared by size and modification time. The differences are listed "
                 "before anything is transferred, and every file can be left out."},
            .note = "Files listed in .gitignore and .ignore are left out by default. Hidden files can be left out too.",
            .choiceName = "Direction",
            .choices =
                {
                    {
                        .label = "Both",
                        .explanation = "New files are copied to the other side, and the newer version of a file "
                                       "replaces the older one. "
                                       "Nothing is deleted.",
                        .excerpt = {"sync_both", 1812, 1080, "The Synchronize dialog with uploads and downloads"},
                    },
                    {
                        .label = "Upload only",
                        .explanation = "New and changed local files are uploaded, also over newer ones on the server. "
                                       "With Delete switched on, files that only exist "
                                       "on the server are deleted there.",
                        .excerpt = {"sync_upload", 1812, 1080, "The Synchronize dialog with uploads only"},
                    },
                    {
                        .label = "Download only",
                        .explanation = "New and changed files of the server are downloaded, also over newer local "
                                       "ones. With Delete switched on, files that only "
                                       "exist locally are deleted.",
                        .excerpt = {"sync_download", 1812, 1080, "The Synchronize dialog with downloads only"},
                    },
                },
            .isMirrored = true,
        };
    }

    ExcerptSectionContent editorContent()
    {
        return {
            .id = "editor",
            .title = "Text, raw text and hex",
            .paragraphs =
                {"Local and remote files open in a tab of the session. A remote file is saved straight to the server. "
                 "If it has changed there in the meantime, the editor asks before it is replaced."},
            .note =
                "Files of up to 10 MiB open in the editor by default. For larger ones the app offers to open them in "
                "another application.",
            .choiceName = "Mode of the editor",
            .choices =
                {
                    {
                        .label = "Text",
                        .explanation = "With syntax colours, for UTF-8 files with one kind of line ending.",
                        .excerpt = {"editor_text", 1516, 1092, "A file in the text mode of the editor"},
                    },
                    {
                        .label = "Raw text",
                        .explanation =
                            "Mixed line endings and bytes that are not valid UTF-8 are marked. They stay as they "
                            "are, unless they are edited.",
                        .excerpt = {"editor_raw", 1516, 1092, "A file in the raw text mode of the editor"},
                    },
                    {
                        .label = "Hex",
                        .explanation = "Shows the bytes of the file, with a search and a jump to an offset. It is "
                                       "a view, bytes are "
                                       "not edited here.",
                        .excerpt = {"editor_hex", 1516, 1092, "A file in the hex view of the editor"},
                    },
                },
            .isMirrored = false,
        };
    }

    ExcerptSectionContent trustContent()
    {
        return {
            .id = "trust",
            .title = "Host keys and certificates",
            .paragraphs = {"Over SSH and FTPS, the identity of a server is checked before a password or a key is sent. "
                           "Plain FTP has no such check."},
            .note = "Passwords are asked for when connecting and never stored.",
            .choiceName = "Kind of server",
            .choices =
                {
                    {
                        .label = "SSH host key",
                        .explanation = "An unknown key is shown with its fingerprint. Once trusted, it is added to the "
                                       "known hosts file. A changed key is refused.",
                        .excerpt = {"host_key", 1000, 790, "The question about an unknown host key"},
                    },
                    {
                        .label = "FTPS certificate",
                        .explanation = "Certificates are checked with the authorities of the system. One that none of "
                                       "them vouches for is "
                                       "shown with its details. It can be rejected, trusted once or trusted always.",
                        .excerpt = {"certificate", 1502, 1012, "The question about a self-signed certificate"},
                    },
                },
            .isMirrored = true,
        };
    }

    ExcerptSectionContent snippetContent()
    {
        return {
            .id = "snippets",
            .title = "Command history and snippets",
            .paragraphs = {"Commands that are needed often are saved as snippets, in folders and with tags. 27 preset "
                           "folders can "
                           "be added, for example for Docker, Git, systemd and Kubernetes."},
            .note = "",
            .choiceName = "Panel",
            .choices =
                {
                    {
                        .label = "Snippets",
                        .explanation = "A snippet is run in the terminal or inserted there for editing.",
                        .excerpt = {"snippets", 1524, 1000, "The Command Snippets panel"},
                    },
                    {
                        .label = "Placeholders",
                        .explanation = "A placeholder such as {{branch}} becomes a field that is filled in before the "
                                       "command runs.",
                        .excerpt = {"snippet_variables", 1524, 1000, "The Fill Variables dialog with a preview"},
                    },
                    {
                        .label = "History",
                        .explanation = "Commands from bash, zsh and fish are recorded per host. They can be searched, "
                                       "pinned and run again.",
                        .excerpt = {"history", 1524, 1000, "The Command History panel"},
                    },
                },
            .isMirrored = false,
        };
    }
}
