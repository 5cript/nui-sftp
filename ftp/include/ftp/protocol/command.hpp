#pragma once

#include <character_set/converter.hpp>
#include <remote_io/remote_error.hpp>
#include <utility/describe.hpp>

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace FileTransferProtocol
{
    /**
     * @brief Every command the client sends. Commands that are not here cannot be sent, among them STRU, MODE, CCC,
     *        PORT and EPRT.
     */
    enum class Verb
    {
        User,
        Password,
        Account,
        Authenticate,
        ProtectionBufferSize,
        DataProtection,
        Features,
        Options,
        RepresentationType,
        PrintWorkingDirectory,
        ChangeWorkingDirectory,
        ChangeToParentDirectory,
        MakeDirectory,
        RemoveEmptyDirectory,
        Delete,
        RenameFrom,
        RenameTo,
        Size,
        ModificationTime,
        SetModificationTime,
        Site,
        MachineListSingle,
        MachineListDirectory,
        Status,
        System,
        ExtendedPassive,
        Passive,
        Restart,
        Retrieve,
        Store,
        Append,
        List,
        NameList,
        Abort,
        Noop,
        Quit,
    };
    BOOST_DESCRIBE_ENUM(
        Verb,
        User,
        Password,
        Account,
        Authenticate,
        ProtectionBufferSize,
        DataProtection,
        Features,
        Options,
        RepresentationType,
        PrintWorkingDirectory,
        ChangeWorkingDirectory,
        ChangeToParentDirectory,
        MakeDirectory,
        RemoveEmptyDirectory,
        Delete,
        RenameFrom,
        RenameTo,
        Size,
        ModificationTime,
        SetModificationTime,
        Site,
        MachineListSingle,
        MachineListDirectory,
        Status,
        System,
        ExtendedPassive,
        Passive,
        Restart,
        Retrieve,
        Store,
        Append,
        List,
        NameList,
        Abort,
        Noop,
        Quit
    )

    /**
     * @brief The three or four letters of @p verb on the wire, "RETR" for Verb::Retrieve.
     *
     * @return Nothing for a value that is no Verb.
     */
    std::optional<std::string_view> wireName(Verb verb);

    /**
     * @brief How a server reads the arguments of commands.
     */
    struct ArgumentEncoding
    {
        /**
         * @brief Converts arguments from UTF-8 to the character set of the server's file names, nothing sends them as
         *        they are.
         */
        std::shared_ptr<CharacterSets::Converter const> names{};
        /**
         * @brief The server reads Telnet (RFC 959 5.3), so 0xFF is doubled, IAC IAC. Others would take both bytes.
         */
        bool telnet{true};
    };

    struct Command
    {
        Verb verb{Verb::Noop};
        /** @brief The bytes after the space, empty for a command without one. */
        std::string argument{};

        /**
         * @brief Puts a Telnet Data Mark in front, which a server that reads Telnet drops. Others do not know the
         *        command then, or do not answer it.
         */
        bool behindDataMark{false};

        /**
         * @brief The bytes to send: the verb, a space and the argument when there is one, CRLF (RFC 959 5.3).
         *
         * @param encoding The arguments of USER, PASS and ACCT name no files and are never converted.
         * @return InvalidPath when the argument holds a CR, an LF or a NUL or a character the server's character set
         *         lacks, or when EPSV has an argument (EPSV ALL would forbid PASV for the rest of the session). Nothing
         *         may be sent then. A verb that is no Verb is a coding error: it asserts, and fails without an assert
         *         in a release build.
         */
        std::expected<std::string, RemoteIo::RemoteError> encode(ArgumentEncoding const& encoding = {}) const;

        /**
         * @brief The command for logs and transcripts: the verb alone, arguments can hold passwords and private paths.
         */
        std::string toLogString() const;
    };
}
