#pragma once

#include <proxy/tunnel.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <future>
#include <map>
#include <string>

namespace Proxy::Test
{
    /** @brief The next @p count bytes of @p socket. Fails instead of hanging when they do not come in 10 s. */
    inline std::string
    readWithin(boost::asio::io_context& context, boost::asio::ip::tcp::socket& socket, std::size_t count)
    {
        std::string bytes(count, '\0');
        bool done = false;
        boost::asio::async_read(
            socket,
            boost::asio::buffer(bytes),
            [&done](boost::system::error_code error, std::size_t)
            {
                EXPECT_FALSE(error) << error.message();
                done = true;
            }
        );
        context.run_for(std::chrono::seconds{10});
        if (!done)
        {
            ADD_FAILURE() << "The tunnel did not deliver " << count << " bytes";
            boost::system::error_code ignored{};
            socket.close(ignored);
            context.run();
        }
        context.restart();
        return bytes;
    }

    /** @brief A listener with a full accept queue, so a connect to it stays under way. */
    class FullListener
    {
      public:
        explicit FullListener(boost::asio::io_context& context)
            : acceptor_{context}
            , filler_{context}
        {
            acceptor_.open(boost::asio::ip::tcp::v4());
            acceptor_.bind({boost::asio::ip::make_address("127.0.0.1"), 0});
            acceptor_.listen(0);
            filler_.connect(acceptor_.local_endpoint());
        }

        boost::asio::ip::tcp::endpoint endpoint() const
        {
            return acceptor_.local_endpoint();
        }

      private:
        boost::asio::ip::tcp::acceptor acceptor_;
        boost::asio::ip::tcp::socket filler_;
    };

    /** @brief A name look-up from a table, failing for names it does not have. */
    inline Detail::NameLookup lookupOf(std::map<std::string, Detail::Endpoints> table)
    {
        return [table = std::move(table)](
                   std::string const& host, std::uint16_t
               ) -> std::expected<Detail::Endpoints, std::string>
        {
            const auto entry = table.find(host);
            if (entry == table.end())
                return std::unexpected(std::string{"unknown name"});
            return entry->second;
        };
    }

    /** @brief Name look-ups that hang until the gate is destroyed. */
    class LookupGate
    {
      public:
        LookupGate() = default;
        ~LookupGate()
        {
            open_.set_value();
        }
        LookupGate(LookupGate const&) = delete;
        LookupGate(LookupGate&&) = delete;
        LookupGate& operator=(LookupGate const&) = delete;
        LookupGate& operator=(LookupGate&&) = delete;

        /** @param entered Runs on the look-up's thread when the look-up starts. */
        Detail::NameLookup hangingLookup(std::function<void()> entered = {})
        {
            return [opened = opened_, entered = std::move(entered)](
                       std::string const&, std::uint16_t
                   ) -> std::expected<Detail::Endpoints, std::string>
            {
                if (entered)
                    entered();
                opened.wait();
                return std::unexpected(std::string{"the gate opened"});
            };
        }

      private:
        std::promise<void> open_{};
        std::shared_future<void> opened_{open_.get_future().share()};
    };
}
