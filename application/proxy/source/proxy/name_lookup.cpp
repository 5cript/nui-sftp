#include "cancellation.hpp"
#include "name_lookup.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/execution/outstanding_work.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/prefer.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <fmt/format.h>

#include <memory>
#include <mutex>
#include <thread>

namespace Proxy::Detail
{
    namespace
    {
        namespace asio = boost::asio;
        using asio::ip::tcp;

        /** @brief Shared by a look-up's thread and the coroutine waiting for it. */
        struct LookupState
        {
            std::mutex mutex{};
            std::optional<std::expected<Endpoints, std::string>> result{};
            /** @brief The waiting coroutine's timer, none once the coroutine stopped waiting. */
            asio::steady_timer* waiting{nullptr};
        };

        /** @brief Ends the wait when the coroutine leaves, also when its frame is destroyed unfinished. */
        class Abandonment
        {
          public:
            explicit Abandonment(std::shared_ptr<LookupState> state)
                : state_{std::move(state)}
            {}
            ~Abandonment()
            {
                std::scoped_lock lock{state_->mutex};
                state_->waiting = nullptr;
            }
            Abandonment(Abandonment const&) = delete;
            Abandonment(Abandonment&&) = delete;
            Abandonment& operator=(Abandonment const&) = delete;
            Abandonment& operator=(Abandonment&&) = delete;

          private:
            std::shared_ptr<LookupState> state_;
        };

        std::unexpected<ProxyError> failure(ProxyErrorKind kind, std::string message)
        {
            return std::unexpected(ProxyError{.kind = kind, .message = std::move(message)});
        }
    }

    std::expected<Endpoints, std::string> systemNameLookup(std::string const& host, std::uint16_t port)
    {
        asio::io_context context{1};
        tcp::resolver resolver{context};
        boost::system::error_code error{};
        const auto results = resolver.resolve(host, std::to_string(port), error);
        if (error)
            return std::unexpected(error.message());
        Endpoints endpoints{};
        for (auto const& entry : results)
            endpoints.push_back(entry.endpoint());
        if (endpoints.empty())
            return std::unexpected(std::string{"The name has no addresses"});
        return endpoints;
    }

    asio::awaitable<std::expected<Endpoints, ProxyError>>
    lookUp(std::string host, std::uint16_t port, std::string what, Clock::time_point deadline, NameLookup lookup)
    {
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(cancelledError());
        boost::system::error_code addressError{};
        const auto address = asio::ip::make_address(host, addressError);
        if (!addressError)
            co_return Endpoints{tcp::endpoint{address, port}};

        // Untracked, so the thread's copy does not keep the caller's io_context running.
        const auto executor =
            asio::prefer(co_await asio::this_coro::executor, asio::execution::outstanding_work.untracked);
        asio::steady_timer timer{executor, deadline};
        auto state = std::make_shared<LookupState>();
        state->waiting = &timer;
        const Abandonment abandonment{state};
        std::thread{
            [state, executor, lookup = std::move(lookup), host, port]()
            {
                auto result = lookup(host, port);
                std::scoped_lock lock{state->mutex};
                if (state->waiting == nullptr)
                    return;
                state->result = std::move(result);
                asio::post(
                    executor,
                    [state]()
                    {
                        std::scoped_lock lock{state->mutex};
                        if (state->waiting != nullptr)
                            state->waiting->cancel();
                    }
                );
            }
        }.detach();

        co_await timer.async_wait(asio::as_tuple(asio::use_awaitable));
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(cancelledError());
        std::optional<std::expected<Endpoints, std::string>> result{};
        {
            std::scoped_lock lock{state->mutex};
            result = std::move(state->result);
        }
        if (!result)
            co_return failure(ProxyErrorKind::TimedOut, fmt::format("Looking up {} {} took too long", what, host));
        if (!*result)
            co_return failure(
                ProxyErrorKind::NoConnection, fmt::format("Looking up {} {} failed: {}", what, host, result->error())
            );
        co_return std::move(**result);
    }
}
