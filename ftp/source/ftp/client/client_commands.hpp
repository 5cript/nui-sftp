#pragma once

#include <ftp/client/control_connection.hpp>
#include <ftp/protocol/command.hpp>
#include <ftp/protocol/reply.hpp>
#include <remote_io/remote_error.hpp>

#include <boost/asio/awaitable.hpp>

#include <expected>
#include <optional>
#include <string>

namespace FileTransferProtocol::Detail
{
    /**
     * @brief Runs @p command. A cancel that came with the reply counts too, the next co_await would throw.
     */
    boost::asio::awaitable<std::expected<Reply, RemoteIo::RemoteError>>
    ask(ControlConnection& connection, Command command);

    /**
     * @brief The letter 0xFF is in the server's character set, "я" in Windows-1251. Nothing for UTF-8 and for a set
     *        without a letter there.
     */
    std::optional<std::string> telnetEscapeLetter(ArgumentEncoding const& encoding);

    /**
     * @brief The working directory as the server names it.
     *
     * vsftpd doubles 0xFF in the reply, other servers do not. In a character set where it is a letter, a path with two
     * of them in a row is entered once per connection to learn which kind of server this is. That may leave the
     * connection in another directory.
     */
    boost::asio::awaitable<std::expected<std::string, RemoteIo::RemoteError>>
    workingDirectory(ControlConnection& connection);
}
