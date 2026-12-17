#pragma once

#include <log/log.hpp>
#include <utility/error_message.hpp>
#include <utility/json_utf8.hpp>

#include <nui/rpc.hpp>
#include <nlohmann/json.hpp>
#include <fmt/format.h>
#include <boost/asio/strand.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/steady_timer.hpp>
#include <traits/functions.hpp>

#include <string>
#include <string_view>
#include <concepts>
#include <ranges>
#include <memory>
#include <chrono>
#include <exception>
#include <tuple>
#include <type_traits>
#include <utility>

// TODO: split and document this file!
namespace RpcHelper
{
    namespace Detail
    {
        template <typename ArgsTuple>
        struct CallOperatorApplyTypesOnly
        {};

        template <typename... Args>
        struct CallOperatorApplyTypesOnly<std::tuple<Args...>>
        {
            template <typename F>
            static void apply(F&& func)
            {
                return std::forward<F>(func).template operator()<Args...>();
            }
        };

        template <typename>
        struct DebugPrintType;

        template <typename T>
        struct pop_front
        {};

        template <typename T, typename... List>
        struct pop_front<std::tuple<T, List...>>
        {
            using type = std::tuple<List...>;
        };

        template <>
        struct pop_front<std::tuple<>>
        {
            using type = std::tuple<>;
        };

        template <typename TupleT>
        using pop_front_t = typename pop_front<TupleT>::type;

        /**
         * @brief @p argument for a second try of a call: numbers as they are, everything else as JSON with U+FFFD
         *        for every byte that is not UTF-8.
         */
        template <typename T>
        auto withValidUtf8Argument(T const& argument)
        {
            if constexpr (std::is_arithmetic_v<T>)
                return argument;
            else
                return Utility::withValidUtf8(nlohmann::json(argument));
        }
    }

    /**
     * @brief Calls @p name in the frontend like Nui::RpcHub::callRemote, but never throws. Text that is not UTF-8,
     *        which the JSON dump refuses, is sent again with U+FFFD for every invalid byte; any other failure is
     *        logged.
     */
    template <typename... Args>
    void callRemoteSafely(Nui::RpcHub const& hub, std::string const& name, Args const&... arguments) noexcept
    {
        const auto logFailure = [&name](std::exception const& error) noexcept
        {
            try
            {
                Log::error("Failed to call '{}' in the frontend: {}", name, Utility::errorMessage(error));
            }
            catch (...)
            {}
        };
        constexpr int invalidUtf8 = 316;
        try
        {
            hub.callRemote(name, arguments...);
            return;
        }
        catch (nlohmann::json::type_error const& error)
        {
            if (error.id != invalidUtf8)
                return logFailure(error);
        }
        catch (std::exception const& error)
        {
            return logFailure(error);
        }

        try
        {
            Log::warn("The call of '{}' in the frontend carries text that is not UTF-8, it is sent replaced.", name);
            hub.callRemote(name, Detail::withValidUtf8Argument(arguments)...);
        }
        catch (std::exception const& error)
        {
            logFailure(error);
        }
    }

    /**
     * @brief @ref callRemoteSafely for a JSON value, which may be written as a braced list.
     */
    inline void callRemoteSafely(Nui::RpcHub const& hub, std::string const& name, nlohmann::json const& json) noexcept
    {
        callRemoteSafely<nlohmann::json>(hub, name, json);
    }

    /**
     * @brief Calls one function of the frontend from any thread, any number of times. A call that waits for the
     *        JavaScript thread owns what it sends, it may run after this object is gone.
     */
    class RpcInCorrectThread
    {
      public:
        RpcInCorrectThread(Nui::Window& wnd, Nui::RpcHub& hub, std::string const& responseId)
            : wnd_{&wnd}
            , hub_{&hub}
            , responseId_{std::make_shared<const std::string>(responseId)}
        {}
        RpcInCorrectThread(RpcInCorrectThread&&) = default;
        RpcInCorrectThread& operator=(RpcInCorrectThread&&) = default;
        RpcInCorrectThread(RpcInCorrectThread const&) = default;
        RpcInCorrectThread& operator=(RpcInCorrectThread const&) = default;
        ~RpcInCorrectThread() = default;

        void operator()(nlohmann::json&& json) const
        {
            wnd_->runInJavascriptThread(
                [hub = hub_, responseId = responseId_, json = std::move(json)]()
                {
                    callRemoteSafely(*hub, *responseId, json);
                }
            );
        }

      protected:
        Nui::Window* wnd_;
        Nui::RpcHub* hub_;
        std::shared_ptr<const std::string> responseId_;
    };

    class RpcOnce
    {
      public:
        RpcOnce(Nui::Window& wnd, Nui::RpcHub& hub, std::string const& responseId)
            : wnd_{&wnd}
            , hub_{&hub}
            , responseId_{responseId}
        {}
        /**
         * @brief Takes over the reply of @p other, which counts as answered from then on, so a reply through it is
         *        dropped with a warning instead of going out under an empty id.
         */
        RpcOnce(RpcOnce&& other) noexcept
            : wnd_{other.wnd_}
            , hub_{other.hub_}
            , responseId_{std::move(other.responseId_)}
            , called_{std::exchange(other.called_, true)}
        {}
        RpcOnce& operator=(RpcOnce&& other) noexcept
        {
            if (this != &other)
            {
                wnd_ = other.wnd_;
                hub_ = other.hub_;
                responseId_ = std::move(other.responseId_);
                called_ = std::exchange(other.called_, true);
            }
            return *this;
        }
        RpcOnce(RpcOnce const&) = delete;
        RpcOnce& operator=(RpcOnce const&) = delete;
        ~RpcOnce() = default;

        /**
         * @brief The reply was sent, or handed to another RpcOnce.
         */
        bool answered() const noexcept
        {
            return called_;
        }

        void operator()(nlohmann::json&& json) const
        {
            if (called_)
            {
                Log::warn(
                    "RPC response with id '{}' already sent. Not sending: {}",
                    responseId_,
                    json.dump(4, ' ', false, nlohmann::json::error_handler_t::replace)
                );
                return;
            }
            called_ = true;

            wnd_->runInJavascriptThread(
                [hub = hub_, responseId = std::move(responseId_), json = std::move(json)]()
                {
                    callRemoteSafely(*hub, responseId, json);
                }
            );
        }

        void error(std::string const& message) const
        {
            if (called_)
            {
                Log::warn("RPC response with id '{}' already sent. Not sending error: {}", responseId_, message);
                return;
            }
            called_ = true;

            wnd_->runInJavascriptThread(
                [hub = hub_, responseId = std::move(responseId_), message]()
                {
                    callRemoteSafely(*hub, responseId, {{"success", false}, {"error", message}});
                }
            );
        }

      private:
        Nui::Window* wnd_;
        Nui::RpcHub* hub_;
        mutable std::string responseId_;
        mutable bool called_{false};
    };

    /**
     * @brief Calls @p function and answers @p reply with the message of an exception it throws, which the log names as
     *        the failure of @p failing.
     */
    template <typename ReplyT, typename FunctionT>
    void answeringExceptions(ReplyT const& reply, std::string_view failing, FunctionT&& function)
    {
        try
        {
            std::forward<FunctionT>(function)();
        }
        catch (std::exception const& exception)
        {
            Log::error("{} failed: {}", failing, Utility::errorMessage(exception));
            reply.error(Utility::errorMessage(exception));
        }
        catch (...)
        {
            Log::error("{} failed with an unknown exception", failing);
            reply.error("Unknown error");
        }
    }

    /**
     * @brief A completion callback that answers @p reply, an RpcOnce or what answers like one, with @p answer, called
     *        as (reply, result) on the thread that completes the call. An exception @p answer throws is answered with
     *        its message.
     */
    template <typename ReplyT, typename AnswerT>
    auto answerOnCompletion(ReplyT&& reply, AnswerT&& answer)
    {
        return [reply = std::forward<ReplyT>(reply),
                   answer = std::forward<AnswerT>(answer)]<typename ResultT>(ResultT&& result) mutable
        {
            answeringExceptions(
                reply,
                "Answering a completed call",
                [&]()
                {
                    answer(std::as_const(reply), std::forward<ResultT>(result));
                }
            );
        };
    }

    class ParameterVerifyView
    {
      private:
        RpcOnce& rpcOnce_;
        nlohmann::json const& json_;
        std::string const functionName_;

      public:
        ParameterVerifyView(RpcOnce& rpcOnce, std::string const& functionName, nlohmann::json const& json)
            : rpcOnce_{rpcOnce}
            , json_{json}
            , functionName_{functionName}
        {}
        ~ParameterVerifyView() = default;
        ParameterVerifyView(ParameterVerifyView const&) = delete;
        ParameterVerifyView& operator=(ParameterVerifyView const&) = delete;

        // Lets not have this view moveable somewhere, to avoid it being used after the original json is gone
        ParameterVerifyView(ParameterVerifyView&&) = delete;
        ParameterVerifyView& operator=(ParameterVerifyView&&) = delete;

        template <typename KeyT, typename... KeysT>
        requires(std::convertible_to<KeyT, std::string_view> && (std::convertible_to<KeysT, std::string_view> && ...))
        bool hasValueDeep(KeyT&& key, KeysT&&... keys)
        {
            std::vector<std::string> keyChain{};

            auto onFail = [this, &keyChain]()
            {
                keyChain.pop_back();
                rpcOnce_({
                    {
                        "error",
                        fmt::format(
                            "Missing parameter to function '{}': {}",
                            functionName_,
                            keyChain | std::views::join | std::ranges::to<std::string>()
                        ),
                    },
                });
                return false;
            };

            auto iter = json_.find(key);
            auto currentEnd = end(json_);

            auto checkOnce = [&iter, &keyChain, &onFail, &currentEnd](std::string_view key)
            {
                keyChain.push_back(std::string{key});
                keyChain.push_back(".");
                if (iter == currentEnd)
                    return onFail();
                currentEnd = end(*iter);
                return true;
            };

            auto findNext = [&iter, &checkOnce](std::string_view key)
            {
                iter = iter->find(key);
                return checkOnce(key);
            };

            return checkOnce(key) && (findNext(keys) && ...);
        }
    };

    template <typename FunctionT>
    auto rpcSafe(RpcOnce&& rpcOnce, FunctionT&& func)
    {
        return [rpcOnce = std::make_shared<RpcOnce>(std::move(rpcOnce)),
                   func = std::forward<FunctionT>(func)](auto&&... args) mutable
        {
            try
            {
                if constexpr (std::is_invocable_v<FunctionT, RpcOnce&&, decltype(args)...>)
                    func(std::move(*rpcOnce), std::forward<decltype(args)>(args)...);
                else if constexpr (std::is_invocable_v<FunctionT, decltype(args)...>)
                    func(std::forward<decltype(args)>(args)...);
                else
                    static_assert(false, "FunctionT is not callable with the given arguments");
            }
            catch (const std::exception& e)
            {
                (*rpcOnce)({{"error", Utility::errorMessage(e)}});
            }
        };
    }

    class StrandRpc
    {
      public:
        StrandRpc(boost::asio::any_io_executor executor, Nui::Window& wnd, Nui::RpcHub& hub)
            : executor_{executor}
            , strand_{std::make_shared<boost::asio::strand<boost::asio::any_io_executor>>(executor_)}
            , wnd_{&wnd}
            , hub_{&hub}
            , timer_{executor_}
        {}

        StrandRpc(
            boost::asio::any_io_executor executor,
            std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand,
            Nui::Window& wnd,
            Nui::RpcHub& hub
        )
            : executor_{executor}
            , strand_{std::move(strand)}
            , wnd_{&wnd}
            , hub_{&hub}
            , timer_{executor_}
        {}

        virtual ~StrandRpc() = default;
        StrandRpc(StrandRpc const&) = delete;
        StrandRpc& operator=(StrandRpc const&) = delete;
        StrandRpc(StrandRpc&&) = default;
        StrandRpc& operator=(StrandRpc&&) = default;

        template <typename FunctionT>
        void registerOnStrand(std::string_view functionName, FunctionT&& func)
        {
            // (RpcReply&&, Param1, Param2, ...) => (Param1, Param2, ...)
            using ArgsTuple = Detail::pop_front_t<typename Traits::FunctionTraits<std::decay_t<FunctionT>>::ArgsTuple>;

            // Call lambda with template arguments FunctionT, Param1, Param2, ... and no parameters.
            Detail::CallOperatorApplyTypesOnly<ArgsTuple>::apply(
                [this,
                    functionName = std::string{functionName},
                    func = std::forward<FunctionT>(func)]<typename... ParameterTs>() mutable
                {
                    // Register function that is wrapped in a strand execute call:
                    registeredFunctions_.emplace_back(hub_->autoRegisterFunction(
                        functionName,
                        [this,
                            func = std::move(func),
                            functionName](std::string responseId, ParameterTs&&... parameters)
                        {
                            strand_->execute(
                                [responseId = std::move(responseId),
                                    ... parameters = std::forward<ParameterTs>(parameters),
                                    func,
                                    wnd = wnd_,
                                    hub = hub_]() mutable
                                {
                                    // Threadsafe do:
                                    RpcHelper::rpcSafe(
                                RpcHelper::RpcOnce{*wnd, *hub, std::move(responseId)},
                                [&parameters..., &func](RpcOnce&& reply) mutable {
                                    // Call actual function
                                    func(std::move(reply), std::forward<ParameterTs>(parameters)...);
                                })();
                                }
                            );
                        }
                    ));
                }
            );
        }

        /**
         * @brief Like registerOnStrand(), but @p func runs on the thread the call arrives on: for what must not wait
         *        for the work on the strand.
         */
        template <typename FunctionT>
        void registerOffStrand(std::string_view functionName, FunctionT&& func)
        {
            using ArgsTuple = Detail::pop_front_t<typename Traits::FunctionTraits<std::decay_t<FunctionT>>::ArgsTuple>;

            Detail::CallOperatorApplyTypesOnly<ArgsTuple>::apply(
                [this,
                    functionName = std::string{functionName},
                    func = std::forward<FunctionT>(func)]<typename... ParameterTs>() mutable
                {
                    registeredFunctions_.emplace_back(hub_->autoRegisterFunction(
                        functionName,
                        [func = std::move(func),
                            wnd = wnd_,
                            hub = hub_](std::string responseId, ParameterTs&&... parameters)
                        {
                            RpcHelper::rpcSafe(
                                RpcHelper::RpcOnce{*wnd, *hub, std::move(responseId)},
                                [&parameters..., &func](RpcOnce&& reply)
                                {
                                    func(std::move(reply), std::forward<ParameterTs>(parameters)...);
                                }
                            )();
                        }
                    ));
                }
            );
        }

        class Proxy
        {
          private:
            StrandRpc* parent_;
            std::string functionName;

          public:
            Proxy(StrandRpc* parent, std::string functionName)
                : parent_(parent)
                , functionName(std::move(functionName))
            {}

            template <typename... Args>
            void perform(Args&&... args)
            {
                parent_->registerOnStrand(functionName, std::forward<Args>(args)...);
            }

            template <typename... Args>
            void performOffStrand(Args&&... args)
            {
                parent_->registerOffStrand(functionName, std::forward<Args>(args)...);
            }
        };
        Proxy on(std::string_view functionName)
        {
            return Proxy{this, std::string{functionName}};
        }

        void within_strand_do(auto&& func) const
        {
            if (!strand_->running_in_this_thread())
                return strand_->execute(std::forward<decltype(func)>(func));
            func();
        }

        void within_strand_do_no_recurse(auto&& func) const
        {
            return strand_->execute(std::forward<decltype(func)>(func));
        }

        void within_strand_do_delayed(auto&& func, std::chrono::steady_clock::duration delay)
        {
            timer_.expires_after(delay);
            timer_.async_wait(
                [func = std::forward<decltype(func)>(func)](auto const& ec)
                {
                    if (ec)
                        Log::info("Timer canceled in within_strand_do_delayed: {}", Utility::errorMessage(ec));

                    // Run func anyway, if its because of a shutdown, it will stop early.
                    func();
                }
            );
        }

      protected:
        boost::asio::any_io_executor executor_{};
        std::shared_ptr<boost::asio::strand<boost::asio::any_io_executor>> strand_;
        Nui::Window* wnd_;
        Nui::RpcHub* hub_;
        std::vector<Nui::RpcHub::AutoUnregister> registeredFunctions_{};
        boost::asio::steady_timer timer_;
    };
}