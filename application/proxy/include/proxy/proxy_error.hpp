#pragma once

#include <string>

namespace Proxy
{
    enum class ProxyErrorKind
    {
        /** @brief No TCP connection to any address of the proxy. */
        NoConnection,
        /** @brief The proxy demands a login and none was given. */
        UserRequired,
        /** @brief The proxy refused the user and password. */
        AuthenticationFailed,
        /** @brief The proxy refused the tunnel, by its rules or for a reason of its own. */
        Refused,
        /**
         * @brief The proxy could not reach the target: no route, host unreachable, connection refused or timed out
         *        there, or an address type it does not take.
         */
        TargetUnreachable,
        /** @brief The deadline passed. */
        TimedOut,
        /** @brief The proxy's answer is not what the protocol allows. */
        MalformedReply,
        /** @brief The route or the target cannot be used, before anything was sent. */
        InvalidRequest,
        /** @brief The caller closed the socket or cancelled the operation. */
        Cancelled
    };

    struct ProxyError
    {
        ProxyErrorKind kind{ProxyErrorKind::Refused};
        std::string message{};
    };
}
