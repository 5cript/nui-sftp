#include <ssh/sftp_messages.hpp>
#include <paths/utf8.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-optional.hpp>

#include <cassert>
#include <concepts>
#include <limits>
#include <utility>

namespace SecureShell
{
    namespace
    {
        enum class MessageType : std::uint8_t
        {
            Initialize = 1u,
            Version = 2u,
            Open = 3u,
            Close = 4u,
            Lstat = 7u,
            StatHandle = 8u,
            SetHandleAttributes = 10u,
            Remove = 13u,
            Stat = 17u,
            Rename = 18u,
            Status = 101u,
            Handle = 102u,
            Attributes = 105u,
            Extended = 200u,
        };

        constexpr std::uint32_t openRead = 0x01u;
        constexpr std::uint32_t openWrite = 0x02u;
        constexpr std::uint32_t openCreate = 0x08u;
        constexpr std::uint32_t openExclusive = 0x20u;

        constexpr std::uint32_t attributeSize = 0x01u;
        constexpr std::uint32_t attributeOwner = 0x02u;
        constexpr std::uint32_t attributePermissions = 0x04u;
        constexpr std::uint32_t attributeTimes = 0x08u;

        constexpr std::size_t lengthBytes = sizeof(std::uint32_t);
        /** @brief The longest handle the protocol allows. */
        constexpr std::size_t maximumHandleLength = 256u;

        template <std::unsigned_integral NumberT>
        void appendNumber(std::string& target, NumberT number)
        {
            for (int shift = std::numeric_limits<NumberT>::digits - 8; shift >= 0; shift -= 8)
                target.push_back(static_cast<char>(static_cast<std::uint8_t>(number >> shift)));
        }

        /**
         * @brief A request while its fields are added.
         */
        class Message
        {
          public:
            explicit Message(MessageType type)
            {
                number(static_cast<std::uint8_t>(type));
            }

            Message(MessageType type, std::uint32_t id)
                : Message{type}
            {
                number(id);
            }

            template <std::unsigned_integral NumberT>
            Message& number(NumberT value)
            {
                appendNumber(body_, value);
                return *this;
            }

            Message& text(std::string_view value)
            {
                number(static_cast<std::uint32_t>(value.size()));
                body_.append(value);
                return *this;
            }

            /**
             * @brief The request as it is sent, behind its length.
             */
            std::string whole() const
            {
                std::string message;
                message.reserve(lengthBytes + body_.size());
                appendNumber(message, static_cast<std::uint32_t>(body_.size()));
                message.append(body_);
                return message;
            }

          private:
            std::string body_{};
        };

        std::uint32_t modeOf(std::filesystem::perms permissions)
        {
            return static_cast<std::uint32_t>(permissions & std::filesystem::perms::mask);
        }

        /**
         * @brief Takes the fields of an answer one after another, nothing once one goes past its end.
         */
        class Fields
        {
          public:
            explicit Fields(std::string_view body)
                : rest_{body}
            {}

            template <std::unsigned_integral NumberT>
            std::optional<NumberT> number()
            {
                if (rest_.size() < sizeof(NumberT))
                    return std::nullopt;
                std::uint64_t value = 0u;
                for (const char byte : rest_.substr(0u, sizeof(NumberT)))
                    value = (value << 8u) | static_cast<std::uint8_t>(byte);
                rest_.remove_prefix(sizeof(NumberT));
                return static_cast<NumberT>(value);
            }

            std::optional<std::string_view> text()
            {
                const auto length = number<std::uint32_t>();
                if (!length || *length > rest_.size())
                    return std::nullopt;
                const auto value = rest_.substr(0u, *length);
                rest_.remove_prefix(*length);
                return value;
            }

            bool atEnd() const
            {
                return rest_.empty();
            }

          private:
            std::string_view rest_;
        };

        std::optional<SftpAnswer> readVersion(Fields fields)
        {
            return fields.number<std::uint32_t>() >>=
                gimo::and_map(
                    [](std::uint32_t version) -> SftpAnswer
                    {
                        return SftpVersionAnswer{.version = version};
                    }
                );
        }

        std::optional<SftpAnswer> readStatus(Fields fields)
        {
            const auto id = fields.number<std::uint32_t>();
            const auto code = fields.number<std::uint32_t>();
            if (!id || !code)
                return std::nullopt;
            // Old servers send no message.
            const auto message = fields.atEnd() ? std::string_view{} : fields.text();
            if (!message)
                return std::nullopt;
            return SftpStatusAnswer{.id = *id, .code = *code, .message = Paths::sanitizedUtf8(*message)};
        }

        std::optional<SftpAnswer> readHandle(Fields fields)
        {
            const auto id = fields.number<std::uint32_t>();
            const auto handle = fields.text();
            if (!id || !handle || handle->size() > maximumHandleLength)
                return std::nullopt;
            return SftpHandleAnswer{.id = *id, .handle = std::string{*handle}};
        }

        std::optional<SftpAnswer> readAttributes(Fields fields)
        {
            const auto id = fields.number<std::uint32_t>();
            const auto flags = fields.number<std::uint32_t>();
            if (!id || !flags)
                return std::nullopt;
            SftpAttributesAnswer answer{.id = *id};
            if ((*flags & attributeSize) != 0u)
            {
                answer.size = fields.number<std::uint64_t>();
                if (!answer.size)
                    return std::nullopt;
            }
            if ((*flags & attributeOwner) != 0u && !fields.number<std::uint64_t>())
                return std::nullopt;
            if ((*flags & attributePermissions) != 0u)
            {
                answer.mode = fields.number<std::uint32_t>();
                if (!answer.mode)
                    return std::nullopt;
            }
            return answer;
        }

        /**
         * @brief The answer @p body holds, nothing when it is too short for what it says it is.
         */
        std::optional<SftpAnswer> readAnswer(MessageType type, Fields fields)
        {
            switch (type)
            {
                case MessageType::Version:
                    return readVersion(fields);
                case MessageType::Status:
                    return readStatus(fields);
                case MessageType::Handle:
                    return readHandle(fields);
                case MessageType::Attributes:
                    return readAttributes(fields);
                default:
                    return std::nullopt;
            }
        }
    }

    void SftpRequests::append(std::string_view message)
    {
        buffer_.append(message);
    }

    void SftpRequests::initialize()
    {
        append(Message{MessageType::Initialize}.number(sftpProtocolVersion).whole());
    }

    void SftpRequests::stat(std::uint32_t id, Paths::RemotePath const& path)
    {
        append(Message{MessageType::Stat, id}.text(path.value()).whole());
    }

    void SftpRequests::lstat(std::uint32_t id, Paths::RemotePath const& path)
    {
        append(Message{MessageType::Lstat, id}.text(path.value()).whole());
    }

    void SftpRequests::openToRead(std::uint32_t id, Paths::RemotePath const& path)
    {
        append(Message{MessageType::Open, id}.text(path.value()).number(openRead).number(std::uint32_t{0u}).whole());
    }

    void SftpRequests::createToWrite(
        std::uint32_t id,
        Paths::RemotePath const& path,
        std::filesystem::perms permissions
    )
    {
        append(
            Message{MessageType::Open, id}
                .text(path.value())
                .number(openWrite | openCreate | openExclusive)
                .number(attributePermissions)
                .number(modeOf(permissions))
                .whole()
        );
    }

    void SftpRequests::statHandle(std::uint32_t id, std::string_view handle)
    {
        append(Message{MessageType::StatHandle, id}.text(handle).whole());
    }

    void SftpRequests::setAttributes(
        std::uint32_t id,
        std::string_view handle,
        std::filesystem::perms permissions,
        std::optional<std::uint32_t> modificationTime
    )
    {
        auto message = Message{MessageType::SetHandleAttributes, id};
        message.text(handle)
            .number(attributePermissions | (modificationTime ? attributeTimes : 0u))
            .number(modeOf(permissions));
        if (modificationTime)
            message.number(*modificationTime).number(*modificationTime);
        append(message.whole());
    }

    void SftpRequests::closeHandle(std::uint32_t id, std::string_view handle)
    {
        append(Message{MessageType::Close, id}.text(handle).whole());
    }

    void SftpRequests::remove(std::uint32_t id, Paths::RemotePath const& path)
    {
        append(Message{MessageType::Remove, id}.text(path.value()).whole());
    }

    void SftpRequests::rename(std::uint32_t id, Paths::RemotePath const& source, Paths::RemotePath const& destination)
    {
        append(Message{MessageType::Rename, id}.text(source.value()).text(destination.value()).whole());
    }

    void SftpRequests::renameReplacing(
        std::uint32_t id,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    )
    {
        append(
            Message{MessageType::Extended, id}
                .text("posix-rename@openssh.com")
                .text(source.value())
                .text(destination.value())
                .whole()
        );
    }

    void SftpRequests::copyData(
        std::uint32_t id,
        std::string_view source,
        std::string_view destination,
        std::uint64_t offset,
        std::uint64_t length
    )
    {
        assert(length != 0u && "A length of 0 copies the rest of the file");
        append(
            Message{MessageType::Extended, id}
                .text("copy-data")
                .text(source)
                .number(offset)
                .number(length)
                .text(destination)
                .number(offset)
                .whole()
        );
    }

    std::string_view SftpRequests::unsent() const
    {
        return buffer_;
    }

    void SftpRequests::markSent(std::size_t bytes)
    {
        buffer_.erase(0u, bytes);
    }

    void SftpAnswers::append(std::string_view received)
    {
        buffer_.erase(0u, std::exchange(taken_, 0u));
        buffer_.append(received);
    }

    std::expected<std::optional<SftpAnswer>, std::string> SftpAnswers::next()
    {
        const auto rest = std::string_view{buffer_}.substr(taken_);
        const auto length = Fields{rest}.number<std::uint32_t>();
        if (!length)
            return std::nullopt;
        if (*length == 0u || *length > maximumLength)
            return std::unexpected(fmt::format("The server sent an SFTP message of {} bytes", *length));
        if (rest.size() < lengthBytes + *length)
            return std::nullopt;

        const auto type = static_cast<std::uint8_t>(rest[lengthBytes]);
        const auto body = rest.substr(lengthBytes + 1u, *length - 1u);
        auto answer = readAnswer(static_cast<MessageType>(type), Fields{body});
        if (!answer)
            return std::unexpected(fmt::format("The server sent an unusable SFTP message of type {}", type));
        taken_ += lengthBytes + *length;
        return answer;
    }
}
