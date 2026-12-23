#pragma once

#include <proxy/route.hpp>

#include <expected>
#include <string>
#include <string_view>

namespace Proxy
{
    /**
     * @brief Parses a proxy variable's value "scheme://[user[:password]@]host[:port]" like curl: schemes socks5 and
     *        socks (names looked up locally), socks5h (by the proxy) and http, http without a scheme, port 1080
     *        without one, IPv6 literals in brackets, user and password percent-decoded. Unlike curl, socks means
     *        SOCKS5, not SOCKS4: nearly every SOCKS server speaks SOCKS5, and SOCKS4 is not supported.
     *
     * @param variable The variable's name, for the route's source and the messages.
     * @return The route, or why the value cannot be used, naming the variable but not its credentials.
     */
    std::expected<ProxyRoute, std::string> parseProxyUrl(std::string_view value, std::string_view variable);

    /**
     * @brief A value parseProxyUrl() takes, with "***" for its password and without a path, to show it.
     */
    std::string withoutPassword(std::string_view value);
}
