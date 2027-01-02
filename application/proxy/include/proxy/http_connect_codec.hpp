#pragma once

#include <proxy/proxy_error.hpp>
#include <proxy/route.hpp>

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace Proxy
{
    /**
     * @brief The client side of an HTTP CONNECT without IO. The driver peeks at the socket and takes exactly the bytes
     *        consume() names, so nothing behind the end of the proxy's headers leaves the socket.
     */
    class HttpConnectCodec
    {
      public:
        /** @brief The longest answer head that is accepted. */
        static constexpr std::size_t longestHead = 16384u;

        /**
         * @return InvalidRequest for a target or user that cannot go into the request: line breaks, a colon in the
         *         user name.
         */
        static std::expected<HttpConnectCodec, ProxyError> open(ProxyRoute const& route, Target const& target);

        /** @brief The request, once. */
        std::string takeOutput();

        /**
         * @brief Looks at peeked bytes and returns how many of them the driver takes from the socket now: all of them
         *        while the head goes on, up to its end otherwise. result() is set once the head is complete.
         */
        std::size_t consume(std::string_view peeked);

        std::optional<std::expected<void, ProxyError>> const& result() const;

      private:
        HttpConnectCodec(std::string request, bool credentialsSent);
        void finish();

        /** @brief Where the head's last bytes leave the search for its end, an empty line. */
        enum class LineState
        {
            InLine,
            LineStart,
            CarriageReturnAtLineStart,
            HeadEnd
        };

        std::string output_;
        bool credentialsSent_;
        std::string head_;
        LineState lineState_;
        std::optional<std::expected<void, ProxyError>> result_;
    };
}
