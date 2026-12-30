#include <proxy/socks5_codec.hpp>

#include <boost/asio/ip/address.hpp>
#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <cstdint>
#include <utility>

namespace Proxy
{
    namespace
    {
        constexpr char version = 5;
        constexpr char loginVersion = 1;
        constexpr char connectCommand = 1;
        constexpr unsigned char noAuthentication = 0x00u;
        constexpr unsigned char userAndPassword = 0x02u;
        constexpr unsigned char noAcceptableMethod = 0xffu;
        /** @brief A SOCKS4 answer starts with 0 and a reply code from 0x5a to 0x5d. */
        constexpr char socks4AnswerVersion = 0;
        constexpr unsigned char lowestSocks4Reply = 0x5au;
        constexpr unsigned char highestSocks4Reply = 0x5du;
        constexpr unsigned char addressIpv4 = 1u;
        constexpr unsigned char addressName = 3u;
        constexpr unsigned char addressIpv6 = 4u;
        constexpr std::size_t longestField = 255u;
        constexpr std::size_t methodAnswerLength = 2u;
        constexpr std::size_t loginAnswerLength = 2u;
        constexpr std::size_t replyHeadLength = 4u;
        constexpr std::size_t portLength = 2u;

        std::unexpected<ProxyError> failure(ProxyErrorKind kind, std::string message)
        {
            return std::unexpected(ProxyError{.kind = kind, .message = std::move(message)});
        }

        void appendField(std::string& bytes, std::string_view field)
        {
            bytes.push_back(static_cast<char>(field.size()));
            bytes.append(field);
        }

        std::expected<std::string, ProxyError> connectRequest(ProxyRoute const& route, Target const& target)
        {
            std::string request{version, connectCommand, 0};
            boost::system::error_code error{};
            const auto address = boost::asio::ip::make_address(target.host, error);
            if (!error && address.is_v4())
            {
                request.push_back(static_cast<char>(addressIpv4));
                for (const auto byte : address.to_v4().to_bytes())
                    request.push_back(static_cast<char>(byte));
            }
            else if (!error)
            {
                request.push_back(static_cast<char>(addressIpv6));
                for (const auto byte : address.to_v6().to_bytes())
                    request.push_back(static_cast<char>(byte));
            }
            else if (!route.remoteNameResolution)
                return failure(
                    ProxyErrorKind::InvalidRequest,
                    fmt::format("The name {} has to be looked up before it goes to the SOCKS5 proxy", target.host)
                );
            else if (target.host.empty() || target.host.size() > longestField)
                return failure(ProxyErrorKind::InvalidRequest, "A SOCKS5 proxy takes names of 1 to 255 bytes only");
            else
            {
                request.push_back(static_cast<char>(addressName));
                appendField(request, target.host);
            }
            request.push_back(static_cast<char>(target.port >> 8u));
            request.push_back(static_cast<char>(target.port & 0xffu));
            return request;
        }

        ProxyError replyError(unsigned char reply)
        {
            const auto error = [reply](ProxyErrorKind kind, std::string_view reason)
            {
                return ProxyError{
                    .kind = kind, .message = fmt::format("The SOCKS5 proxy answered {} ({})", reason, reply)
                };
            };
            switch (reply)
            {
                case 1u:
                    return error(ProxyErrorKind::Refused, "with a general failure");
                case 2u:
                    return error(ProxyErrorKind::Refused, "that its rules do not allow the connection");
                case 3u:
                    return error(ProxyErrorKind::TargetUnreachable, "that the network is unreachable");
                case 4u:
                    return error(ProxyErrorKind::TargetUnreachable, "that the host is unreachable");
                case 5u:
                    return error(ProxyErrorKind::TargetUnreachable, "that the server refused the connection");
                case 6u:
                    return error(ProxyErrorKind::TargetUnreachable, "that the connection timed out");
                case 7u:
                    return error(ProxyErrorKind::Refused, "that it does not support the connect command");
                case 8u:
                    return error(ProxyErrorKind::TargetUnreachable, "that it does not support the address type");
                default:
                    return error(ProxyErrorKind::Refused, "with an unknown refusal");
            }
        }
    }

    std::expected<Socks5Codec, ProxyError> Socks5Codec::open(ProxyRoute const& route, Target const& target)
    {
        if (route.user && route.user->size() > longestField)
            return failure(ProxyErrorKind::InvalidRequest, "A SOCKS5 proxy takes user names of up to 255 bytes only");
        if (route.password && route.password->size() > longestField)
            return failure(ProxyErrorKind::InvalidRequest, "A SOCKS5 proxy takes passwords of up to 255 bytes only");
        return connectRequest(route, target) >>= gimo::and_map(
                   [&route](std::string request)
                   {
                       return Socks5Codec{route, std::move(request)};
                   }
               );
    }

    Socks5Codec::Socks5Codec(ProxyRoute const& route, std::string request)
        : user_{route.user}
        , password_{route.password}
        , request_{std::move(request)}
        , output_{}
        , answer_{}
        , answerLength_{methodAnswerLength}
        , stage_{Stage::Method}
        , result_{}
    {
        if (user_)
            output_ = std::string{version, 2, static_cast<char>(noAuthentication), static_cast<char>(userAndPassword)};
        else
            output_ = std::string{version, 1, static_cast<char>(noAuthentication)};
    }

    std::string Socks5Codec::takeOutput()
    {
        return std::exchange(output_, std::string{});
    }

    std::size_t Socks5Codec::bytesWanted() const
    {
        if (stage_ == Stage::Finished)
            return 0u;
        return answerLength_ - answer_.size();
    }

    void Socks5Codec::feed(std::string_view bytes)
    {
        answer_.append(bytes.substr(0, bytesWanted()));
        if (stage_ != Stage::Finished && answer_.size() == answerLength_)
            advance();
    }

    std::optional<std::expected<void, ProxyError>> const& Socks5Codec::result() const
    {
        return result_;
    }

    void Socks5Codec::advance()
    {
        switch (stage_)
        {
            case Stage::Method:
                onMethod();
                break;
            case Stage::Login:
                onLogin();
                break;
            case Stage::ReplyHead:
                onReplyHead();
                break;
            case Stage::ReplyAddressLength:
                stage_ = Stage::ReplyAddress;
                answerLength_ += static_cast<unsigned char>(answer_.back()) + portLength;
                break;
            case Stage::ReplyAddress:
                finish({});
                break;
            case Stage::Finished:
                break;
        }
    }

    void Socks5Codec::onMethod()
    {
        const auto method = static_cast<unsigned char>(answer_[1]);
        if (answer_[0] == socks4AnswerVersion && method >= lowestSocks4Reply && method <= highestSocks4Reply)
            return finish(failure(ProxyErrorKind::MalformedReply, "The proxy speaks SOCKS4, only SOCKS5 is supported"));
        if (answer_[0] != version)
            return finish(failure(ProxyErrorKind::MalformedReply, "The proxy does not speak SOCKS5"));
        if (method == noAcceptableMethod && !user_)
            return finish(failure(ProxyErrorKind::UserRequired, "The proxy requires a user name"));
        if (method == noAcceptableMethod)
            return finish(failure(ProxyErrorKind::Refused, "The SOCKS5 proxy accepts no login by user and password"));
        if (method == userAndPassword && user_)
        {
            const auto password = password_.value_or(std::string{});
            output_ = std::string{loginVersion};
            appendField(output_, *user_);
            appendField(output_, password);
            answer_.clear();
            answerLength_ = loginAnswerLength;
            stage_ = Stage::Login;
            return;
        }
        if (method != noAuthentication)
            return finish(
                failure(ProxyErrorKind::MalformedReply, "The SOCKS5 proxy chose a method that was not offered")
            );
        onLogin();
    }

    void Socks5Codec::onLogin()
    {
        if (stage_ == Stage::Login && answer_[1] != 0)
            return finish(failure(ProxyErrorKind::AuthenticationFailed, "The proxy refused the user name or password"));
        output_ = request_;
        answer_.clear();
        answerLength_ = replyHeadLength;
        stage_ = Stage::ReplyHead;
    }

    void Socks5Codec::onReplyHead()
    {
        const auto reply = static_cast<unsigned char>(answer_[1]);
        if (answer_[0] != version)
            return finish(failure(ProxyErrorKind::MalformedReply, "The proxy's answer to the connect is not SOCKS5"));
        if (reply != 0u)
            return finish(std::unexpected(replyError(reply)));
        switch (static_cast<unsigned char>(answer_[3]))
        {
            case addressIpv4:
                answerLength_ += 4u + portLength;
                stage_ = Stage::ReplyAddress;
                return;
            case addressIpv6:
                answerLength_ += 16u + portLength;
                stage_ = Stage::ReplyAddress;
                return;
            case addressName:
                answerLength_ += 1u;
                stage_ = Stage::ReplyAddressLength;
                return;
            default:
                return finish(
                    failure(ProxyErrorKind::MalformedReply, "The SOCKS5 proxy answered an unknown address type")
                );
        }
    }

    void Socks5Codec::finish(std::expected<void, ProxyError> outcome)
    {
        result_ = std::move(outcome);
        stage_ = Stage::Finished;
        output_.clear();
    }
}
