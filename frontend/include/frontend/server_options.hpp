#pragma once

#include <persistence/state/session_options.hpp>
#include <persistence/state/sftp_options.hpp>

#include <string>

/**
 * @brief The transfer options of a remote session, nothing for a local one.
 */
Persistence::SftpOptions const* transferOptionsOf(Persistence::SessionOptions const& options);

/**
 * @brief The address of the server of @p options as user@host:port, with brackets around IPv6 hosts. Empty for a local
 *        session.
 */
std::string serverAddressOf(Persistence::SessionOptions const& options, std::string const& user);
