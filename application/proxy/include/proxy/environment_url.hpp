#pragma once

#include <proxy/route.hpp>

#include <expected>
#include <string>
#include <string_view>

namespace Proxy
{
    /**
     * @brief Why a proxy variable's value cannot be used. Holds nothing of its credentials.
     */
    struct ProxyUrlError
    {
        enum class Reason
        {
            /** @brief The scheme is in scheme. */
            UnsupportedScheme,
            /** @brief Unsupported too, but not named: it may be a piece of the credentials. */
            UnreadableScheme,
            SlashInCredentials,
            UserEncoding,
            PasswordEncoding,
            ColonInUser,
            Ipv6WithoutBracket,
            TextAfterIpv6,
            /** @brief A colon outside of brackets or a percent sign: the credentials may be in there. */
            UnreadableHost,
            NoHost,
            InvalidPort,
        };

        Reason reason;
        std::string variable{};
        std::string scheme{};

        /** @brief In English, for the errors of a connect and the log. */
        std::string toString() const;

        /** @brief For the settings, which translate it. */
        std::string toLocalizedMessage() const;
    };

    /**
     * @brief Parses a proxy variable's value "scheme://[user[:password]@]host[:port]" like curl: schemes socks5 and
     *        socks (names looked up locally), socks5h (by the proxy) and http, http without a scheme, port 1080
     *        without one, IPv6 literals in brackets, user and password percent-decoded. Unlike curl, socks means
     *        SOCKS5, not SOCKS4: nearly every SOCKS server speaks SOCKS5, and SOCKS4 is not supported.
     *
     * @param variable The variable's name, for the route's source and the messages.
     * @return The route, or why the value cannot be used.
     */
    std::expected<ProxyRoute, ProxyUrlError> parseProxyUrl(std::string_view value, std::string_view variable);

    /**
     * @brief A value parseProxyUrl() takes, with "***" for its password and without a path, to show it.
     */
    std::string withoutPassword(std::string_view value);
}
