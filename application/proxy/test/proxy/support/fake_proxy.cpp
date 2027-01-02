#include "fake_proxy.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/experimental/awaitable_operators.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <future>
#include <istream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>

namespace Proxy::Test
{
    namespace
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;
        using asio::use_awaitable;
    }

    struct FakeProxy::Implementation
    {
        FakeProxyScript script;
        // Before the context: the coroutines it destroys last touch them.
        std::atomic<int> connections{0};
        std::atomic<int> tunnels{0};
        std::atomic<int> connectRequests{0};
        std::atomic<int> stalledRequests{0};
        std::atomic<int> logins{0};
        mutable std::mutex mutex{};
        std::vector<RequestedTarget> targets{};
        /** @brief Forwarded tunnels that have not ended on both sides, under mutex. */
        int openTunnels{0};
        mutable std::condition_variable tunnelClosed{};
        /** @brief The client sockets of forwarded tunnels, only touched on the proxy's thread. */
        std::set<tcp::socket*> forwardedClients{};
        asio::io_context context{1};
        tcp::acceptor acceptor{context, tcp::endpoint{asio::ip::make_address("127.0.0.1"), 0}};
        /** @brief Kept apart from the acceptor, which stopListening() closes. */
        std::uint16_t port{acceptor.local_endpoint().port()};
        std::function<void()> stallCallback{};
        std::thread thread{};

        explicit Implementation(FakeProxyScript givenScript)
            : script{std::move(givenScript)}
        {}

        void record(RequestedTarget target)
        {
            std::scoped_lock lock{mutex};
            targets.push_back(std::move(target));
        }

        bool stallsThisConnect()
        {
            const auto index = stalledRequests.fetch_add(1);
            return index >= script.firstStalledConnect && index < script.firstStalledConnect + script.stalledConnects;
        }

        bool refusesThisLogin()
        {
            const auto index = logins.fetch_add(1);
            return script.firstRefusedLogin && index >= *script.firstRefusedLogin;
        }

        bool refusesThisConnect()
        {
            const auto index = connectRequests.fetch_add(1);
            return index >= script.firstRefusedConnect && index < script.firstRefusedConnect + script.refusedConnects;
        }

        asio::awaitable<void> write(tcp::socket& socket, std::string bytes)
        {
            if (!script.splitReply)
            {
                co_await asio::async_write(socket, asio::buffer(bytes), use_awaitable);
                co_return;
            }
            for (const auto byte : bytes)
                co_await asio::async_write(socket, asio::buffer(&byte, 1u), use_awaitable);
        }

        /** @brief Waits until the client goes away. */
        asio::awaitable<void> stallUntilClosed(tcp::socket& socket)
        {
            if (stallCallback)
                stallCallback();
            char byte{};
            co_await asio::async_read(socket, asio::buffer(&byte, 1u), use_awaitable);
        }

        /**
         * @brief Copies what @p from sends to @p to and passes its end on, the other direction stays open as with a
         *        real proxy. A connection that breaks closes both.
         */
        static asio::awaitable<void> pipe(tcp::socket& from, tcp::socket& to)
        {
            std::array<char, 16384> buffer{};
            boost::system::error_code error{};
            while (!error)
            {
                const auto [readError, count] =
                    co_await from.async_read_some(asio::buffer(buffer), asio::as_tuple(use_awaitable));
                error = readError;
                if (!error)
                    std::tie(error, std::ignore) = co_await asio::async_write(
                        to, asio::buffer(buffer.data(), count), asio::as_tuple(use_awaitable)
                    );
            }
            boost::system::error_code ignored{};
            if (error == asio::error::eof)
            {
                to.shutdown(tcp::socket::shutdown_send, ignored);
                co_return;
            }
            from.close(ignored);
            to.close(ignored);
        }

        bool forwards() const
        {
            return script.forwardTo || script.forwardToRequested;
        }

        /** @brief Where a forwarded tunnel to @p target leads, nothing for a name the proxy does not know. */
        std::optional<tcp::endpoint> destinationOf(RequestedTarget const& target) const
        {
            if (script.forwardTo)
                return tcp::endpoint{asio::ip::make_address("127.0.0.1"), *script.forwardTo};
            const auto named = script.names.find(target.host);
            const auto host = named == script.names.end() ? target.host : named->second;
            boost::system::error_code error{};
            const auto address = asio::ip::make_address(host, error);
            if (error)
                return std::nullopt;
            return tcp::endpoint{address, target.port};
        }

        /** @brief Answers @p client with @p refusal when the target cannot be reached, else forwards. */
        asio::awaitable<void>
        forward(tcp::socket& client, std::string answer, std::string refusal, RequestedTarget target)
        {
            tcp::socket server{context};
            const auto destination = destinationOf(target);
            boost::system::error_code connectError{asio::error::host_not_found};
            if (destination)
                std::tie(connectError) = co_await server.async_connect(*destination, asio::as_tuple(use_awaitable));
            if (connectError)
            {
                co_await write(client, std::move(refusal));
                co_return;
            }
            tunnels.fetch_add(1);
            {
                std::scoped_lock lock{mutex};
                ++openTunnels;
            }
            forwardedClients.insert(&client);
            struct Ending
            {
                Implementation& proxy;
                tcp::socket& client;
                tcp::socket& server;
                ~Ending()
                {
                    proxy.forwardedClients.erase(&client);
                    boost::system::error_code ignored{};
                    client.close(ignored);
                    server.close(ignored);
                    std::scoped_lock lock{proxy.mutex};
                    --proxy.openTunnels;
                    proxy.tunnelClosed.notify_all();
                }
            } const ending{*this, client, server};
            if (script.greetingWithReply)
            {
                std::array<char, 1024> first{};
                const auto count = co_await server.async_read_some(asio::buffer(first), use_awaitable);
                co_await write(client, answer + std::string{first.data(), count});
            }
            else
                co_await write(client, std::move(answer));
            using namespace asio::experimental::awaitable_operators;
            co_await (pipe(client, server) && pipe(server, client));
        }

        asio::awaitable<void>
        succeed(tcp::socket& socket, std::string answer, std::string refusal, RequestedTarget target)
        {
            if (forwards())
                co_return co_await forward(socket, std::move(answer), std::move(refusal), std::move(target));
            tunnels.fetch_add(1);
            if (script.greetingWithReply)
                co_await write(socket, answer + std::string{targetGreeting});
            else
            {
                co_await write(socket, std::move(answer));
                co_await asio::async_write(socket, asio::buffer(targetGreeting), use_awaitable);
            }
            std::array<char, 1024> buffer{};
            while (socket.is_open())
            {
                const auto count = co_await socket.async_read_some(asio::buffer(buffer), use_awaitable);
                co_await asio::async_write(socket, asio::buffer(buffer.data(), count), use_awaitable);
            }
        }

        asio::awaitable<std::string> readField(tcp::socket& socket)
        {
            unsigned char length{};
            co_await asio::async_read(socket, asio::buffer(&length, 1u), use_awaitable);
            std::string field(length, '\0');
            co_await asio::async_read(socket, asio::buffer(field), use_awaitable);
            co_return field;
        }

        asio::awaitable<void> serveSocks5(tcp::socket& socket)
        {
            std::array<unsigned char, 2> greeting{};
            co_await asio::async_read(socket, asio::buffer(greeting), use_awaitable);
            std::string methods(greeting[1], '\0');
            co_await asio::async_read(socket, asio::buffer(methods), use_awaitable);
            if (script.closeInHandshake)
                co_return;
            if (script.stall)
                co_return co_await stallUntilClosed(socket);
            const auto wanted = static_cast<char>(script.login ? 2 : 0);
            if (!methods.contains(wanted))
            {
                co_await write(socket, std::string{5, static_cast<char>(0xff)});
                co_return;
            }
            co_await write(socket, std::string{5, wanted});
            if (script.login)
            {
                char version{};
                co_await asio::async_read(socket, asio::buffer(&version, 1u), use_awaitable);
                const auto user = co_await readField(socket);
                const auto password = co_await readField(socket);
                const bool accepted =
                    user == script.login->user && password == script.login->password && !refusesThisLogin();
                co_await write(socket, std::string{1, static_cast<char>(accepted ? 0 : 1)});
                if (!accepted)
                    co_return;
            }
            std::array<unsigned char, 4> head{};
            co_await asio::async_read(socket, asio::buffer(head), use_awaitable);
            std::string host{};
            if (head[3] == 3u)
                host = co_await readField(socket);
            else
            {
                std::string address(head[3] == 1u ? 4u : 16u, '\0');
                co_await asio::async_read(socket, asio::buffer(address), use_awaitable);
                if (head[3] == 1u)
                {
                    asio::ip::address_v4::bytes_type bytes{};
                    std::copy(address.begin(), address.end(), bytes.begin());
                    host = asio::ip::address_v4{bytes}.to_string();
                }
                else
                {
                    asio::ip::address_v6::bytes_type bytes{};
                    std::copy(address.begin(), address.end(), bytes.begin());
                    host = asio::ip::address_v6{bytes}.to_string();
                }
            }
            std::array<unsigned char, 2> port{};
            co_await asio::async_read(socket, asio::buffer(port), use_awaitable);
            const RequestedTarget target{
                .host = host, .port = static_cast<std::uint16_t>(port[0] << 8u | port[1]), .addressType = head[3]
            };
            record(target);
            if (stallsThisConnect())
                co_return co_await stallUntilClosed(socket);
            const auto reply = [](unsigned char code)
            {
                return std::string{5, static_cast<char>(code), 0, 1, 0, 0, 0, 0, 0, 0};
            };
            if (refusesThisConnect())
            {
                co_await write(socket, reply(script.socksRefusal));
                co_return;
            }
            co_await succeed(socket, std::string{5, 0, 0, 1, 127, 0, 0, 1, 0x04, 0x38}, reply(5u), target);
        }

        asio::awaitable<void> serveHttp(tcp::socket& socket)
        {
            asio::streambuf buffer{};
            co_await asio::async_read_until(socket, buffer, "\r\n\r\n", use_awaitable);
            std::istream stream{&buffer};
            std::string method{};
            std::string authority{};
            stream >> method >> authority;
            const auto colon = authority.rfind(':');
            auto host = authority.substr(0, colon);
            if (host.starts_with('['))
                host = host.substr(1, host.size() - 2u);
            const RequestedTarget target{
                .host = host,
                .port = static_cast<std::uint16_t>(std::stoi(authority.substr(colon + 1u))),
                .addressType = 0
            };
            record(target);
            std::string request{std::istreambuf_iterator<char>{stream}, {}};
            if (script.closeInHandshake)
                co_return;
            if (script.stall || stallsThisConnect())
                co_return co_await stallUntilClosed(socket);
            if (script.login &&
                (!request.contains(
                     "Proxy-Authorization: Basic " + basicCredentials(script.login->user, script.login->password) +
                     "\r\n"
                 ) ||
                 refusesThisLogin()))
            {
                co_await write(
                    socket,
                    script.httpVersion +
                        " 407 Proxy Authentication Required\r\nProxy-Authenticate: Basic realm=\"fake\"\r\n"
                        "Content-Length: 0\r\n\r\n"
                );
                co_return;
            }
            if (refusesThisConnect())
            {
                co_await write(socket, script.httpVersion + " " + script.httpRefusal + "\r\nContent-Length: 0\r\n\r\n");
                co_return;
            }
            co_await succeed(
                socket,
                script.httpVersion + " 200 Connection established\r\nProxy-agent: fake\r\n\r\n",
                script.httpVersion + " 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n",
                target
            );
        }

        asio::awaitable<void> serve(tcp::socket socket)
        {
            try
            {
                if (script.kind == ProxyKind::Socks5)
                    co_await serveSocks5(socket);
                else
                    co_await serveHttp(socket);
            }
            catch (boost::system::system_error const&)
            {
                // The client went away.
            }
        }

        asio::awaitable<void> acceptAll()
        {
            while (acceptor.is_open())
            {
                auto [error, socket] = co_await acceptor.async_accept(asio::as_tuple(use_awaitable));
                if (error)
                    continue;
                connections.fetch_add(1);
                asio::co_spawn(context, serve(std::move(socket)), asio::detached);
            }
        }
    };

    FakeProxy::FakeProxy(FakeProxyScript script)
        : impl_{std::make_unique<Implementation>(std::move(script))}
    {
        asio::co_spawn(impl_->context, impl_->acceptAll(), asio::detached);
        impl_->thread = std::thread{[this]
            {
                impl_->context.run();
            }};
    }

    FakeProxy::~FakeProxy()
    {
        impl_->context.stop();
        impl_->thread.join();
    }

    std::uint16_t FakeProxy::port() const
    {
        return impl_->port;
    }

    int FakeProxy::connections() const
    {
        return impl_->connections.load();
    }

    int FakeProxy::tunnels() const
    {
        return impl_->tunnels.load();
    }

    std::vector<RequestedTarget> FakeProxy::requestedTargets() const
    {
        std::scoped_lock lock{impl_->mutex};
        return impl_->targets;
    }

    bool FakeProxy::waitUntilNoTunnelIsOpen(std::chrono::milliseconds timeout) const
    {
        std::unique_lock lock{impl_->mutex};
        return impl_->tunnelClosed.wait_for(
            lock,
            timeout,
            [this]()
            {
                return impl_->openTunnels == 0;
            }
        );
    }

    void FakeProxy::cutTunnels()
    {
        std::promise<void> done{};
        asio::post(
            impl_->context,
            [this, &done]()
            {
                for (auto* client : impl_->forwardedClients)
                {
                    boost::system::error_code ignored{};
                    client->set_option(asio::socket_base::linger{true, 0}, ignored);
                    client->close(ignored);
                }
                done.set_value();
            }
        );
        done.get_future().wait();
    }

    void FakeProxy::stopListening()
    {
        std::promise<void> done{};
        asio::post(
            impl_->context,
            [this, &done]()
            {
                boost::system::error_code ignored{};
                impl_->acceptor.close(ignored);
                done.set_value();
            }
        );
        done.get_future().wait();
    }

    void FakeProxy::onStall(std::function<void()> callback)
    {
        impl_->stallCallback = std::move(callback);
    }

    ProxyRoute FakeProxy::route() const
    {
        ProxyRoute route{};
        route.kind = impl_->script.kind;
        route.host = "127.0.0.1";
        route.port = port();
        route.source = "test";
        return route;
    }

    std::string basicCredentials(std::string_view user, std::string_view password)
    {
        static constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const auto input = std::string{user} + ":" + std::string{password};
        std::string output{};
        for (std::size_t index = 0u; index < input.size(); index += 3u)
        {
            const auto available = std::min<std::size_t>(input.size() - index, 3u);
            std::uint32_t group = 0u;
            for (std::size_t offset = 0u; offset < 3u; ++offset)
                group = (group << 8u) | (offset < available ? static_cast<unsigned char>(input[index + offset]) : 0u);
            for (std::size_t sextet = 0u; sextet < 4u; ++sextet)
                output.push_back(sextet <= available ? alphabet[(group >> (18u - 6u * sextet)) & 0x3fu] : '=');
        }
        return output;
    }
}
