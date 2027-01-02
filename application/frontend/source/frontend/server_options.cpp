#include <frontend/server_options.hpp>

#include <fmt/format.h>

#include <variant>

namespace
{
    std::string formatAddress(std::string const& user, std::string const& host, int port)
    {
        if (host.find(':') != std::string::npos)
            return fmt::format("{}@[{}]:{}", user, host, port);
        return fmt::format("{}@{}:{}", user, host, port);
    }
}

Persistence::SftpOptions const* transferOptionsOf(Persistence::SessionOptions const& options)
{
    if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
        return &ssh->sftpOptions.value();
    if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
        return &ftp->sftpOptions.value();
    return nullptr;
}

std::string serverAddressOf(Persistence::SessionOptions const& options, std::string const& user)
{
    if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
        return formatAddress(user, ssh->host, ssh->port.value_or(22));
    if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
        return formatAddress(user, ftp->host, ftp->effectivePort());
    return {};
}
