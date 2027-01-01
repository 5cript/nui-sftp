#pragma once

#include <paths/remote_path.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace SecureShell
{
    /**
     * @brief The SFTP version the client speaks, the only one whose messages these classes know.
     */
    constexpr std::uint32_t sftpProtocolVersion = 3u;

    /**
     * @brief The requests a copy on the server needs, one after another in a buffer that waits to be sent. libssh
     *        exports no function to send a request it does not know, such as copy-data.
     */
    class SftpRequests
    {
      public:
        void initialize();
        void stat(std::uint32_t id, Paths::RemotePath const& path);
        /**
         * @brief Asks for the attributes of a link itself, not of the file it points to.
         */
        void lstat(std::uint32_t id, Paths::RemotePath const& path);
        void openToRead(std::uint32_t id, Paths::RemotePath const& path);
        /**
         * @brief Creates a file to write to, the server refuses when anything exists at @p path.
         */
        void createToWrite(std::uint32_t id, Paths::RemotePath const& path, std::filesystem::perms permissions);
        void statHandle(std::uint32_t id, std::string_view handle);
        /**
         * @param modificationTime In seconds since 1970, also becomes the access time. Both stay when it is unset.
         */
        void setAttributes(
            std::uint32_t id,
            std::string_view handle,
            std::filesystem::perms permissions,
            std::optional<std::uint32_t> modificationTime
        );
        void closeHandle(std::uint32_t id, std::string_view handle);
        void remove(std::uint32_t id, Paths::RemotePath const& path);
        /**
         * @brief Renames a file, the server refuses when anything exists at @p destination.
         */
        void rename(std::uint32_t id, Paths::RemotePath const& source, Paths::RemotePath const& destination);
        /**
         * @brief Renames a file and replaces the one at @p destination, with the extension posix-rename@openssh.com.
         */
        void renameReplacing(std::uint32_t id, Paths::RemotePath const& source, Paths::RemotePath const& destination);
        /**
         * @brief Copies @p length bytes from @p source to the same offset of @p destination, see the extension
         *        copy-data of draft-ietf-secsh-filexfer-extensions.
         * @param length Never 0, which stands for the rest of the file.
         */
        void copyData(
            std::uint32_t id,
            std::string_view source,
            std::string_view destination,
            std::uint64_t offset,
            std::uint64_t length
        );

        /**
         * @brief What is not sent yet.
         */
        std::string_view unsent() const;
        /**
         * @brief Drops the first @p bytes of @ref unsent.
         */
        void markSent(std::size_t bytes);

      private:
        void append(std::string_view message);

        std::string buffer_{};
    };

    struct SftpVersionAnswer
    {
        std::uint32_t version{0u};
    };

    struct SftpStatusAnswer
    {
        std::uint32_t id{0u};
        std::uint32_t code{0u};
        /** @brief What the server says about it, valid UTF-8. */
        std::string message{};
    };

    struct SftpHandleAnswer
    {
        std::uint32_t id{0u};
        std::string handle{};
    };

    struct SftpAttributesAnswer
    {
        std::uint32_t id{0u};
        std::optional<std::uint64_t> size{};
        /** @brief The mode with the bits for the type of the file. */
        std::optional<std::uint32_t> mode{};
    };

    using SftpAnswer = std::variant<SftpVersionAnswer, SftpStatusAnswer, SftpHandleAnswer, SftpAttributesAnswer>;

    /**
     * @brief Cuts what a server sends into answers. Nothing in it is trusted: lengths are checked before they are used.
     */
    class SftpAnswers
    {
      public:
        /** @brief No answer to a request of SftpRequests is anywhere near as long. */
        static constexpr std::size_t maximumLength = 64u * 1024u;

        void append(std::string_view received);

        /**
         * @brief Takes the next answer.
         * @return Nothing while it has not arrived whole. An error when it is malformed or none that SftpRequests asks
         *         for, the answers after it cannot be told apart then.
         */
        std::expected<std::optional<SftpAnswer>, std::string> next();

      private:
        std::string buffer_{};
        /** @brief How much of the buffer was taken. */
        std::size_t taken_{0u};
    };
}
