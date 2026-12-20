#include <proxy/http_connect_codec.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <utility>

namespace Proxy
{
    namespace
    {
        constexpr std::size_t longestQuotedStatus = 200u;

        std::unexpected<ProxyError> failure(ProxyErrorKind kind, std::string message)
        {
            return std::unexpected(ProxyError{.kind = kind, .message = std::move(message)});
        }

        std::string base64(std::string_view input)
        {
            static constexpr std::string_view alphabet =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string output{};
            output.reserve((input.size() + 2u) / 3u * 4u);
            std::size_t index = 0u;
            while (index < input.size())
            {
                const auto available = std::min<std::size_t>(input.size() - index, 3u);
                std::uint32_t group = 0u;
                for (std::size_t offset = 0u; offset < 3u; ++offset)
                {
                    const auto byte = offset < available ? static_cast<unsigned char>(input[index + offset]) : 0u;
                    group = (group << 8u) | byte;
                }
                for (std::size_t sextet = 0u; sextet < 4u; ++sextet)
                {
                    if (sextet <= available)
                        output.push_back(alphabet[(group >> (18u - 6u * sextet)) & 0x3fu]);
                    else
                        output.push_back('=');
                }
                index += available;
            }
            return output;
        }

        bool hasLineBreak(std::string_view text)
        {
            return text.find_first_of("\r\n") != std::string_view::npos;
        }

        /** @brief The status line for a message: printable bytes only, cut to a readable length. */
        std::string quotable(std::string_view statusLine)
        {
            std::string quoted{};
            for (const auto character : statusLine.substr(0, longestQuotedStatus))
                quoted.push_back(std::isprint(static_cast<unsigned char>(character)) != 0 ? character : '?');
            return quoted;
        }

        /** @brief The status code of "HTTP/1.x NNN reason", nothing when the line is not one. */
        std::optional<int> statusOf(std::string_view statusLine)
        {
            constexpr std::string_view prefix = "HTTP/1.";
            if (!statusLine.starts_with(prefix) || statusLine.size() < prefix.size() + 5u)
                return std::nullopt;
            const auto rest = statusLine.substr(prefix.size());
            const auto digit = [](char character)
            {
                return std::isdigit(static_cast<unsigned char>(character)) != 0;
            };
            if (!digit(rest[0]) || rest[1] != ' ' || !digit(rest[2]) || !digit(rest[3]) || !digit(rest[4]))
                return std::nullopt;
            if (rest.size() > 5u && rest[5] != ' ')
                return std::nullopt;
            return (rest[2] - '0') * 100 + (rest[3] - '0') * 10 + (rest[4] - '0');
        }
    }

    std::expected<HttpConnectCodec, ProxyError> HttpConnectCodec::open(ProxyRoute const& route, Target const& target)
    {
        if (target.host.empty() || hasLineBreak(target.host))
            return failure(ProxyErrorKind::InvalidRequest, "The target's name cannot go into a CONNECT request");
        const auto host = target.host.contains(':') ? fmt::format("[{}]", target.host) : target.host;
        const auto authority = fmt::format("{}:{}", host, target.port);
        std::string request = fmt::format("CONNECT {} HTTP/1.1\r\nHost: {}\r\n", authority, authority);
        if (route.user)
        {
            if (route.user->contains(':'))
                return failure(ProxyErrorKind::InvalidRequest, "A user name for an HTTP proxy cannot contain a colon");
            const auto credentials = fmt::format("{}:{}", *route.user, route.password.value_or(std::string{}));
            request += fmt::format("Proxy-Authorization: Basic {}\r\n", base64(credentials));
        }
        request += "\r\n";
        return HttpConnectCodec{std::move(request), route.user.has_value()};
    }

    HttpConnectCodec::HttpConnectCodec(std::string request, bool credentialsSent)
        : output_{std::move(request)}
        , credentialsSent_{credentialsSent}
        , head_{}
        , lineState_{LineState::InLine}
        , result_{}
    {}

    std::string HttpConnectCodec::takeOutput()
    {
        return std::exchange(output_, std::string{});
    }

    std::size_t HttpConnectCodec::consume(std::string_view peeked)
    {
        if (result_)
            return 0u;
        std::size_t taken = 0u;
        // Lines end in CR LF or, as RFC 9112 lets recipients accept, a bare LF.
        while (taken < peeked.size() && lineState_ != LineState::HeadEnd)
        {
            const auto character = peeked[taken];
            ++taken;
            const auto atLineStart =
                lineState_ == LineState::LineStart || lineState_ == LineState::CarriageReturnAtLineStart;
            if (character == '\n')
                lineState_ = atLineStart ? LineState::HeadEnd : LineState::LineStart;
            else if (character == '\r' && lineState_ == LineState::LineStart)
                lineState_ = LineState::CarriageReturnAtLineStart;
            else
                lineState_ = LineState::InLine;
        }
        head_.append(peeked.substr(0, taken));
        if (lineState_ == LineState::HeadEnd)
            finish();
        else if (head_.size() > longestHead)
            result_ = failure(ProxyErrorKind::MalformedReply, "The proxy's answer has no end of its head");
        return taken;
    }

    std::optional<std::expected<void, ProxyError>> const& HttpConnectCodec::result() const
    {
        return result_;
    }

    void HttpConnectCodec::finish()
    {
        auto statusLine = std::string_view{head_}.substr(0, head_.find('\n'));
        if (statusLine.ends_with('\r'))
            statusLine.remove_suffix(1u);
        const auto status = statusOf(statusLine);
        if (!status)
            result_ =
                failure(ProxyErrorKind::MalformedReply, fmt::format("The proxy answered \"{}\"", quotable(statusLine)));
        else if (*status >= 200 && *status < 300)
            result_ = std::expected<void, ProxyError>{};
        else if (*status == 407 && !credentialsSent_)
            result_ = failure(ProxyErrorKind::UserRequired, "The proxy requires a user name");
        else if (*status == 407)
            result_ = failure(ProxyErrorKind::AuthenticationFailed, "The proxy refused the user name or password");
        else
            result_ = failure(ProxyErrorKind::Refused, fmt::format("The proxy answered \"{}\"", quotable(statusLine)));
    }
}
