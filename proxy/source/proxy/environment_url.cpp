#include <proxy/environment_url.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>

namespace Proxy
{
    namespace
    {
        struct Scheme
        {
            std::string_view name;
            ProxyKind kind;
            bool remoteNameResolution;
        };

        constexpr Scheme schemes[] = {
            {"socks5", ProxyKind::Socks5, false},
            {"socks", ProxyKind::Socks5, false},
            {"socks5h", ProxyKind::Socks5, true},
            {"http", ProxyKind::HttpConnect, true},
        };

        std::optional<int> hexValue(char character)
        {
            if (character >= '0' && character <= '9')
                return character - '0';
            const auto lower = std::tolower(static_cast<unsigned char>(character));
            if (lower >= 'a' && lower <= 'f')
                return lower - 'a' + 10;
            return std::nullopt;
        }

        std::optional<std::string> percentDecoded(std::string_view text)
        {
            std::string decoded{};
            decoded.reserve(text.size());
            for (std::size_t index = 0u; index < text.size(); ++index)
            {
                if (text[index] != '%')
                {
                    decoded.push_back(text[index]);
                    continue;
                }
                if (index + 2u >= text.size())
                    return std::nullopt;
                const auto high = hexValue(text[index + 1u]);
                const auto low = hexValue(text[index + 2u]);
                if (!high || !low)
                    return std::nullopt;
                decoded.push_back(static_cast<char>(*high * 16 + *low));
                index += 2u;
            }
            return decoded;
        }

        std::string lowerCase(std::string_view text)
        {
            std::string lower{text};
            std::ranges::transform(
                lower,
                lower.begin(),
                [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                }
            );
            return lower;
        }

        std::optional<std::uint16_t> portOf(std::string_view text)
        {
            unsigned value = 0u;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value == 0u ||
                value > 65535u)
                return std::nullopt;
            return static_cast<std::uint16_t>(value);
        }

        bool isSchemeCharacter(char character)
        {
            return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '+' || character == '-' ||
                character == '.';
        }

        /**
         * @brief How a message names an unsupported scheme: quoted, unless it may be a piece of the credentials.
         */
        std::string schemeText(std::string const& scheme)
        {
            if (std::ranges::all_of(scheme, isSchemeCharacter))
                return fmt::format("the scheme \"{}\"", scheme);
            return "the scheme";
        }
    }

    std::expected<ProxyRoute, std::string> parseProxyUrl(std::string_view value, std::string_view variable)
    {
        const auto unusable = [&](std::string_view reason)
        {
            return std::unexpected(fmt::format("The proxy in {} cannot be used: {}", variable, reason));
        };
        ProxyRoute route{};
        route.source = std::string{variable};
        auto rest = value;
        const auto schemeEnd = rest.find("://");
        const auto schemeName =
            schemeEnd == std::string_view::npos ? std::string{"http"} : lowerCase(rest.substr(0, schemeEnd));
        const auto scheme = std::ranges::find(schemes, std::string_view{schemeName}, &Scheme::name);
        if (scheme == std::ranges::end(schemes))
            return unusable(
                fmt::format(
                    "{} is not supported (socks5, socks5h, socks and http are), choose \"No proxy\" to connect "
                    "directly",
                    schemeText(schemeName)
                )
            );
        route.kind = scheme->kind;
        route.remoteNameResolution = scheme->remoteNameResolution;
        if (schemeEnd != std::string_view::npos)
            rest = rest.substr(schemeEnd + 3u);
        const auto authority = rest.substr(0, rest.find('/'));
        if (rest.find('@', authority.size()) != std::string_view::npos)
            return unusable("a / in the user name or password has to be written as %2F");
        rest = authority;

        if (const auto at = rest.rfind('@'); at != std::string_view::npos)
        {
            const auto credentials = rest.substr(0, at);
            rest = rest.substr(at + 1u);
            const auto colon = credentials.find(':');
            auto user = percentDecoded(credentials.substr(0, colon));
            if (!user)
                return unusable("the user name has a broken percent encoding");
            if (!user->empty())
                route.user = std::move(*user);
            if (colon != std::string_view::npos)
            {
                auto password = percentDecoded(credentials.substr(colon + 1u));
                if (!password)
                    return unusable("the password has a broken percent encoding");
                route.password = std::move(*password);
            }
        }

        std::string_view portText{};
        if (rest.starts_with('['))
        {
            const auto close = rest.find(']');
            if (close == std::string_view::npos)
                return unusable("an IPv6 address misses its closing bracket");
            route.host = std::string{rest.substr(1, close - 1)};
            const auto after = rest.substr(close + 1u);
            if (!after.empty() && !after.starts_with(':'))
                return unusable("unexpected text after the IPv6 address");
            portText = after.empty() ? std::string_view{} : after.substr(1);
        }
        else
        {
            const auto colon = rest.rfind(':');
            route.host = std::string{rest.substr(0, colon)};
            portText = colon == std::string_view::npos ? std::string_view{} : rest.substr(colon + 1u);
        }
        if (route.host.empty())
            return unusable("there is no host");
        if (!portText.empty())
        {
            const auto port = portOf(portText);
            if (!port)
                return unusable("the port is not a number from 1 to 65535");
            route.port = *port;
        }
        return route;
    }

    std::string withoutPassword(std::string_view value)
    {
        const auto schemeEnd = value.find("://");
        const auto authorityBegin = schemeEnd == std::string_view::npos ? 0u : schemeEnd + 3u;
        const auto authority = value.substr(authorityBegin, value.find('/', authorityBegin) - authorityBegin);
        const auto scheme = value.substr(0, authorityBegin);
        const auto at = authority.rfind('@');
        if (at == std::string_view::npos)
            return fmt::format("{}{}", scheme, authority);
        const auto colon = authority.substr(0, at).find(':');
        if (colon == std::string_view::npos)
            return fmt::format("{}{}", scheme, authority);
        return fmt::format("{}{}:***{}", scheme, authority.substr(0, colon), authority.substr(at));
    }
}
