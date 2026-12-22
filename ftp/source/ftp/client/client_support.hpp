#pragma once

#include <ftp/protocol/reply.hpp>
#include <ftp/protocol/reply_code.hpp>
#include <log/log.hpp>
#include <proxy/proxy_error.hpp>
#include <proxy/route.hpp>
#include <remote_io/remote_error.hpp>
#include <utility/error_message.hpp>

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/cancellation_state.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <fmt/format.h>

#include <exception>
#include <string>
#include <utility>

namespace FileTransferProtocol::Detail
{
    inline constexpr auto useTuple = boost::asio::as_tuple(boost::asio::use_awaitable);

    inline RemoteIo::RemoteError errorOf(RemoteIo::RemoteErrorKind kind, std::string message)
    {
        return RemoteIo::RemoteError{
            .kind = kind,
            .protocol = RemoteIo::Protocol::Ftp,
            .message = std::move(message),
        };
    }

    /**
     * @brief The completion of a coroutine nothing waits for. An exception it ended with is logged as the end of
     *        @p what, then @p end runs: it ends what the coroutine left halfway, a connection as a rule.
     */
    template <typename EndT>
    auto endingOnException(std::string what, EndT end)
    {
        return [what = std::move(what), end = std::move(end)](std::exception_ptr exception) mutable
        {
            if (!exception)
                return;
            Log::error("FTP: {} ended with an exception: {}", what, Utility::errorMessage(exception));
            end();
        };
    }

    inline RemoteIo::RemoteErrorKind kindOf(Proxy::ProxyErrorKind kind)
    {
        switch (kind)
        {
            case Proxy::ProxyErrorKind::NoConnection:
                return RemoteIo::RemoteErrorKind::NoConnection;
            case Proxy::ProxyErrorKind::UserRequired:
            case Proxy::ProxyErrorKind::AuthenticationFailed:
                return RemoteIo::RemoteErrorKind::ProxyAuthenticationFailed;
            case Proxy::ProxyErrorKind::TimedOut:
                return RemoteIo::RemoteErrorKind::TimedOut;
            case Proxy::ProxyErrorKind::Cancelled:
                return RemoteIo::RemoteErrorKind::Cancelled;
            case Proxy::ProxyErrorKind::TargetUnreachable:
                return RemoteIo::RemoteErrorKind::ProxyTargetUnreachable;
            case Proxy::ProxyErrorKind::InvalidRequest:
                return RemoteIo::RemoteErrorKind::Failure;
            case Proxy::ProxyErrorKind::Refused:
            case Proxy::ProxyErrorKind::MalformedReply:
                break;
        }
        return RemoteIo::RemoteErrorKind::ProxyRefused;
    }

    /**
     * @brief @p error with the proxy of @p route named, unless it is a cancel.
     */
    inline RemoteIo::RemoteError throughProxy(RemoteIo::RemoteError error, Proxy::ProxyRoute const& route)
    {
        if (error.kind != RemoteIo::RemoteErrorKind::Cancelled)
            error.message = fmt::format("Failed to connect through the {}: {}", Proxy::describe(route), error.message);
        return error;
    }

    /**
     * @brief What the proxy of @p route answered, or why its handshake failed.
     */
    inline RemoteIo::RemoteError proxyErrorOf(Proxy::ProxyError const& error, Proxy::ProxyRoute const& route)
    {
        return throughProxy(errorOf(kindOf(error.kind), error.message), route);
    }

    inline bool isCancelled(boost::asio::cancellation_state const& state)
    {
        return state.cancelled() != boost::asio::cancellation_type::none;
    }

    /**
     * @brief A 2yz reply.
     */
    inline bool succeeded(Reply const& reply)
    {
        return classifyReply(reply.code) == ReplyClass::PositiveCompletion;
    }

    /**
     * @brief A 4yz or 5yz reply.
     */
    inline bool refused(Reply const& reply)
    {
        const auto replyClass = classifyReply(reply.code);
        return replyClass == ReplyClass::TransientNegative || replyClass == ReplyClass::PermanentNegative;
    }
}
