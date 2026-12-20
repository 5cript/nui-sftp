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
     * @brief The client side of a SOCKS5 handshake (RFC 1928, user and password by RFC 1929) without IO. It names the
     *        exact length of every read, so the driver never takes a byte of the target behind the proxy's reply.
     *
     *        Without a user it offers no authentication only, with one also user and password.
     */
    class Socks5Codec
    {
      public:
        /**
         * @return InvalidRequest for what SOCKS5 cannot carry: a name when the route looks names up locally, a name,
         *         user or password longer than 255 bytes.
         */
        static std::expected<Socks5Codec, ProxyError> open(ProxyRoute const& route, Target const& target);

        /** @brief The bytes to send now, nothing when the proxy has to answer first. */
        std::string takeOutput();

        /** @brief How many bytes the next read may take at most: the rest of the current answer, 0 when finished. */
        std::size_t bytesWanted() const;

        /** @brief Hands over read bytes, at most bytesWanted(). */
        void feed(std::string_view bytes);

        /** @brief Set once the handshake is over: the tunnel stands, or why it does not. */
        std::optional<std::expected<void, ProxyError>> const& result() const;

      private:
        enum class Stage
        {
            Method,
            Login,
            ReplyHead,
            ReplyAddressLength,
            ReplyAddress,
            Finished
        };

        Socks5Codec(ProxyRoute const& route, std::string request);
        void advance();
        void onMethod();
        void onLogin();
        void onReplyHead();
        void finish(std::expected<void, ProxyError> outcome);

        std::optional<std::string> user_;
        std::optional<std::string> password_;
        /** @brief The connect request, sent once a method is agreed. */
        std::string request_;
        std::string output_;
        std::string answer_;
        std::size_t answerLength_;
        Stage stage_;
        std::optional<std::expected<void, ProxyError>> result_;
    };
}
