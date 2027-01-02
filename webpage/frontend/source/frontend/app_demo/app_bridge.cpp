#include <frontend/app_demo/app_bridge.hpp>
#include <frontend/app_demo/simulated_backend.hpp>

#include <version.hpp>

#include <nui/frontend/utility/functions.hpp>

#include <chrono>
#include <ctime>
#include <utility>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr int tickMilliseconds = 50;

        Nui::val support()
        {
            return Nui::val::global("nuiSftpAppFrame");
        }

        std::int64_t unixTime()
        {
            return static_cast<std::int64_t>(std::time(nullptr));
        }
    }

    struct AppBridge::Implementation
    {
        struct Call
        {
            std::string name;
            std::string arguments;
        };

        Nui::val frame;
        SimulatedBackend backend;
        std::vector<Call> calls{};
        bool isProcessing{false};
        Nui::val timer{Nui::val::undefined()};
        double lastTick{Nui::val::global("performance").call<double>("now")};

        Implementation(Nui::val frameElement, std::string languages, Appearance const& appearance, Callbacks callbacks)
            : frame{std::move(frameElement)}
            , backend{{
                  .clock = unixTime,
                  .emit =
                      [this](std::string const& name, nlohmann::json const& payload)
                  {
                      support().call<void>("emit", frame, name, payload.dump());
                  },
                  .reached = std::move(callbacks.reached),
                  .unknownCall =
                      [](std::string const& name)
                  {
                      Nui::val::global("console").call<void>("debug", "Not simulated: " + name);
                  },
                  .languages = std::move(languages),
                  .version = VERSION_NON_DIRTY,
                  .isDark = appearance.isDark,
                  .explorerShare = appearance.explorerShare,
              }}
        {}

        /**
         * @brief Runs what the app asked for since the last time. Calls are never answered from within themselves, a
         *        native backend does not do that either.
         */
        void process()
        {
            isProcessing = false;
            for (auto const& call : std::exchange(calls, {}))
                backend.call(call.name, nlohmann::json::parse(call.arguments));
        }

        void tick()
        {
            const auto now = Nui::val::global("performance").call<double>("now");
            // A page in the background gets no time, a transfer does not jump to its end afterwards.
            constexpr double longestStep = 250.0;
            const auto passed = std::min(longestStep, now - std::exchange(lastTick, now));
            backend.advance(std::chrono::milliseconds{static_cast<std::int64_t>(passed)});
        }
    };

    AppBridge::AppBridge(Nui::val frame, std::string languages, Appearance const& appearance, Callbacks callbacks)
        : impl_{std::make_shared<Implementation>(frame, std::move(languages), appearance, std::move(callbacks))}
    {
        const std::weak_ptr<Implementation> weak = impl_;
        support().call<void>(
            "connect",
            frame,
            Nui::bind(
                [weak](Nui::val name, Nui::val arguments)
                {
                    const auto impl = weak.lock();
                    if (!impl)
                        return;
                    impl->calls.push_back({.name = name.as<std::string>(), .arguments = arguments.as<std::string>()});
                    if (std::exchange(impl->isProcessing, true))
                        return;
                    Nui::val::global("setTimeout")(
                        Nui::bind(
                            [weak]()
                            {
                                if (const auto impl = weak.lock())
                                    impl->process();
                            }
                        ),
                        0
                    );
                },
                std::placeholders::_1,
                std::placeholders::_2
            )
        );
        impl_->timer = Nui::val::global("setInterval")(
            Nui::bind(
                [weak]()
                {
                    if (const auto impl = weak.lock())
                        impl->tick();
                }
            ),
            tickMilliseconds
        );
    }

    bool AppBridge::isTerminalBusy() const
    {
        return impl_->backend.isTerminalBusy();
    }

    AppBridge::~AppBridge()
    {
        Nui::val::global("clearInterval")(impl_->timer);
    }
}
