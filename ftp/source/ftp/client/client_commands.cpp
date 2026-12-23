#include "client_commands.hpp"
#include <character_set/converter.hpp>
#include <ftp/protocol/reply_parsers.hpp>
#include "client_support.hpp"

#include <boost/algorithm/string/replace.hpp>
#include <boost/asio/this_coro.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace FileTransferProtocol::Detail
{
    namespace
    {
        namespace asio = boost::asio;

        asio::awaitable<std::expected<std::string, RemoteIo::RemoteError>>
        reportedDirectory(ControlConnection& connection)
        {
            const auto reply = co_await ask(connection, Command{.verb = Verb::PrintWorkingDirectory});
            if (!reply)
                co_return std::unexpected(reply.error());
            co_return parsePathReply(*reply, Verb::PrintWorkingDirectory);
        }

        /**
         * @brief Whether the server doubles 0xFF in replies, learned with @p reported, a working directory with the
         *        letter twice in a row. Entering it fails when it is doubled. When a directory of that name exists too,
         *        the server reports it doubled again.
         */
        asio::awaitable<std::expected<bool, RemoteIo::RemoteError>>
        askForDoubledReplies(ControlConnection& connection, std::string const& reported)
        {
            const auto entered =
                co_await ask(connection, Command{.verb = Verb::ChangeWorkingDirectory, .argument = reported});
            if (!entered)
                co_return std::unexpected(entered.error());
            if (!succeeded(*entered))
                co_return true;
            const auto again = co_await reportedDirectory(connection);
            if (!again)
                co_return std::unexpected(again.error());
            co_return *again != reported;
        }
    }

    std::optional<std::string> telnetEscapeLetter(ArgumentEncoding const& encoding)
    {
        if (!encoding.names)
            return std::nullopt;
        auto letter = encoding.names->decode("\xFF");
        if (letter == std::string_view{&CharacterSets::Converter::undecodable, 1u})
            return std::nullopt;
        return letter;
    }

    asio::awaitable<std::expected<Reply, RemoteIo::RemoteError>> ask(ControlConnection& connection, Command command)
    {
        auto reply = co_await connection.execute(std::move(command));
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(errorOf(RemoteIo::RemoteErrorKind::Cancelled, "The command was cancelled"));
        co_return reply;
    }

    asio::awaitable<std::expected<std::string, RemoteIo::RemoteError>> workingDirectory(ControlConnection& connection)
    {
        auto directory = co_await reportedDirectory(connection);
        const auto letter = telnetEscapeLetter(connection.encoding());
        if (!directory || !letter || !directory->contains(*letter + *letter))
            co_return directory;
        // A path with an undecodable byte cannot be sent.
        if (!connection.encoding().names->encode(*directory))
            co_return directory;

        if (!connection.serverDoublesInReplies())
        {
            const auto doubles = co_await askForDoubledReplies(connection, *directory);
            if (!doubles)
                co_return std::unexpected(doubles.error());
            connection.serverDoublesInReplies(*doubles);
        }
        if (*connection.serverDoublesInReplies())
            boost::replace_all(*directory, *letter + *letter, *letter);
        co_return directory;
    }
}
