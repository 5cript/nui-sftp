#pragma once

#include <proxy/route.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Proxy::Test
{
    /** @brief What the fake proxy's target says first, as an SSH server would. */
    inline constexpr std::string_view targetGreeting = "SSH-2.0-FakeTarget\r\n";

    struct FakeLogin
    {
        std::string user;
        std::string password;
    };

    /**
     * @brief How the fake proxy behaves on every connection.
     */
    struct FakeProxyScript
    {
        ProxyKind kind{ProxyKind::Socks5};
        /** @brief Demanded from every client. */
        std::optional<FakeLogin> login{};
        /** @brief Logins from this one on are refused even when they match, counted from 0. */
        std::optional<int> firstRefusedLogin{};
        /** @brief The target's greeting goes out in the same write as the proxy's success answer. */
        bool greetingWithReply{true};
        /** @brief The answer goes out one byte per write. */
        bool splitReply{false};
        /** @brief Closes the connection once the client's first request arrived. */
        bool closeInHandshake{false};
        /** @brief Takes the client's first request and never answers. */
        bool stall{false};
        /** @brief Takes stalledConnects connect requests from firstStalledConnect on and never answers them. */
        int stalledConnects{0};
        /** @brief The index of the first stalled connect request, counted from 0. */
        int firstStalledConnect{0};
        /** @brief The SOCKS5 reply code for refusedConnects connect requests from firstRefusedConnect on. */
        unsigned char socksRefusal{0u};
        /** @brief The HTTP status line, "403 Forbidden", for refusedConnects connect requests from firstRefusedConnect
         * on.
         */
        std::string httpRefusal{};
        int refusedConnects{0};
        /** @brief The index of the first refused connect request, counted from 0. */
        int firstRefusedConnect{0};
        /** @brief "HTTP/1.1" or "HTTP/1.0". */
        std::string httpVersion{"HTTP/1.1"};
        /**
         * @brief A port on 127.0.0.1 every tunnel leads to, instead of the proxy's own greeting and echo. With
         *        greetingWithReply the target's first bytes go out in the same write as the success answer.
         */
        std::optional<std::uint16_t> forwardTo{};
        /**
         * @brief Every tunnel leads to the target it was asked for, as a real proxy's. A target it cannot connect to
         *        gets SOCKS5 reply 5 or HTTP 502.
         */
        bool forwardToRequested{false};
        /** @brief The address each name stands for with forwardToRequested, the proxy's own name lookup. */
        std::map<std::string, std::string> names{};
    };

    struct RequestedTarget
    {
        std::string host;
        std::uint16_t port;
        /** @brief SOCKS5's address type: 1 IPv4, 3 name, 4 IPv6. 0 for HTTP. */
        int addressType;
    };

    /**
     * @brief A SOCKS5 or HTTP CONNECT proxy on 127.0.0.1 that is its own target: after its success answer it greets
     *        with targetGreeting and echoes what it gets, unless it forwards. Runs on a thread of its own until
     *        destroyed.
     */
    class FakeProxy
    {
      public:
        explicit FakeProxy(FakeProxyScript script);
        ~FakeProxy();
        FakeProxy(FakeProxy const&) = delete;
        FakeProxy& operator=(FakeProxy const&) = delete;
        FakeProxy(FakeProxy&&) = delete;
        FakeProxy& operator=(FakeProxy&&) = delete;

        std::uint16_t port() const;
        /** @brief The connections it accepted. */
        int connections() const;
        /** @brief The tunnels it answered with success. */
        int tunnels() const;
        std::vector<RequestedTarget> requestedTargets() const;

        /** @brief Waits until every forwarded tunnel ended on both sides. False when that took longer than @p timeout.
         */
        bool waitUntilNoTunnelIsOpen(std::chrono::milliseconds timeout) const;

        /** @brief Resets the client side of every forwarded tunnel, as a proxy that went away. */
        void cutTunnels();

        /** @brief Takes no further connections, the tunnels that stand stay. */
        void stopListening();

        /** @brief Runs on the proxy's thread when a stalling proxy got a request. Set it before anyone connects. */
        void onStall(std::function<void()> callback);

        /** @brief A route to this proxy with the script's kind. */
        ProxyRoute route() const;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };

    /** @brief Base64 as Basic authentication writes it. */
    std::string basicCredentials(std::string_view user, std::string_view password);
}
