#include <frontend/opening/queue_excerpt.hpp>

#include <frontend/browser.hpp>
#include <frontend/opening/app_parts.hpp>
#include <frontend/opening/operation_card.hpp>

#include <ui5-sap-icons/icons/slim-arrow-down.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NuiSftpPage::Opening
{
    namespace
    {
        using namespace std::chrono_literals;

        struct Transfer
        {
            Operation operation;
            /**
             * @brief How much is there when the excerpt comes into view, 0 to 1.
             */
            double start;
            /**
             * @brief In MB each second.
             */
            double speed;
            OperationCard card;
            double bytes;
            double seconds = 0.0;

            Transfer(Operation shown, double start, double speed)
                : operation{std::move(shown)}
                , start{start}
                , speed{speed}
                , card{operation}
                , bytes{start * static_cast<double>(operation.size)}
            {
                advance(0.0);
            }

            void advance(double elapsed)
            {
                constexpr double megabyte = 1024.0 * 1024.0;
                seconds += elapsed;
                // No connection is perfectly even.
                auto const unevenness = 1.0 + 0.09 * std::sin(seconds * 2.1 + speed) + 0.05 * std::sin(seconds * 5.3);
                auto const current = speed * megabyte * unevenness;
                bytes += current * elapsed;
                card.advance(static_cast<std::int64_t>(bytes), current);
            }
        };
        using SharedTransfer = std::shared_ptr<Transfer>;

        // As many as fit in when each of them has its note about being cancelled: nothing scrolls in an excerpt.
        std::vector<SharedTransfer> transfers()
        {
            return {
                std::make_shared<Transfer>(
                    Operation{
                        .from = "/home/demo/website/photos.zip",
                        .into = "/var/www/website/photos.zip",
                        .size = 90596966,
                    },
                    0.37,
                    18.3
                ),
                std::make_shared<Transfer>(
                    Operation{
                        .from = "/home/demo/website/tour.mp4",
                        .into = "/var/www/website/tour.mp4",
                        .size = 212480512,
                    },
                    0.22,
                    23.6
                ),
                std::make_shared<Transfer>(
                    Operation{
                        .from = "/var/www/website/backups/2026-12.tar.gz",
                        .into = "/home/demo/Downloads/2026-12.tar.gz",
                        .size = 121995264,
                        .isUpload = false,
                    },
                    0.12,
                    26.8
                ),
            };
        }
    }

    struct QueueExcerpt::Implementation
    {
        Nui::Observed<std::vector<SharedTransfer>> rows{transfers()};
        Nui::Observed<bool> isPaused{false};
        Nui::Observed<std::string> announcement{};
        Browser::Timer step{};
        Browser::Timer restart{};
        bool isRunning = false;

        bool hasActive() const
        {
            return std::ranges::any_of(
                rows.value(),
                [](SharedTransfer const& transfer)
                {
                    return transfer->card.state() == OperationCard::State::Running;
                }
            );
        }

        void advance()
        {
            static constexpr auto interval = 100ms;
            if (!isRunning || isPaused.value() || !hasActive())
                return;
            step.start(
                interval,
                [this]()
                {
                    for (auto const& transfer : rows.value())
                    {
                        if (transfer->card.state() == OperationCard::State::Running)
                            transfer->advance(std::chrono::duration<double>{interval}.count());
                    }
                    startAgainLater();
                    advance();
                }
            );
        }

        void startAgainLater()
        {
            if (hasActive() || restart.isWaiting())
                return;
            restart.start(
                4500ms,
                [this]()
                {
                    rows = transfers();
                    isPaused.assignChecked(false);
                    advance();
                }
            );
        }

        void togglePause()
        {
            isPaused = !isPaused.value();
            announcement = isPaused.value() ? "The queue is paused." : "The queue goes on.";
            if (isPaused.value())
                step.stop();
            else
                advance();
        }

        void remove(SharedTransfer const& transfer)
        {
            auto const& all = rows.value();
            auto const position = std::ranges::find(all, transfer);
            if (position == all.end())
                return;
            // The card with the button that was clicked is in use until the end of the event.
            auto next = all;
            std::erase(next, transfer);
            rows = std::move(next);
        }

        void act(std::weak_ptr<Transfer> const& clicked)
        {
            auto const transfer = clicked.lock();
            if (!transfer)
                return;
            if (transfer->card.state() == OperationCard::State::Running)
            {
                transfer->card.cancel();
                announcement = "The transfer was cancelled.";
            }
            else
                remove(transfer);
            startAgainLater();
        }

        // As in the app: what has ended already leaves the list, what is running stays as cancelled.
        void cancelAll()
        {
            std::vector<SharedTransfer> left{};
            std::ranges::copy_if(
                rows.value(),
                std::back_inserter(left),
                [](SharedTransfer const& transfer)
                {
                    return transfer->card.state() == OperationCard::State::Running;
                }
            );
            for (auto const& transfer : left)
                transfer->card.cancel();
            if (left.size() != rows.value().size())
                rows = std::move(left);
            announcement = "All transfers were cancelled.";
            startAgainLater();
        }

        Nui::ElementRenderer controls()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::header;
            using Nui::Elements::span;

            auto const arrow = []()
            {
                return span{
                    class_ = "script-nui-button script-nui-split-button-dropdown app-part",
                    "data-variant"_attr = "regular",
                    "aria-hidden"_attr = "true",
                }(Ui5Icons::slim_arrow_down());
            };
            // clang-format off
            return header{class_ = "opq-controls"}(
                button{
                    class_ = "script-nui-button",
                    type = "button",
                    "data-variant"_attr = "regular",
                    onClick = [this]() {
                        togglePause();
                    }
                }(
                    Nui::observe(isPaused),
                    [](bool isPausedNow) -> Nui::ElementRenderer {
                        return fragment(
                            AppParts::lineIcon(isPausedNow ? AppParts::LineIcon::Play : AppParts::LineIcon::Pause),
                            span{}(isPausedNow ? "Continue" : "Pause")
                        );
                    }
                ),
                div{class_ = "script-nui-split-button", "data-dropdown"_attr = "data-dropdown"}(
                    button{
                        class_ = "script-nui-button script-nui-split-button-main",
                        type = "button",
                        "data-variant"_attr = "regular",
                        onClick = [this]() {
                            cancelAll();
                        }
                    }(span{class_ = "script-nui-split-button-label"}("Cancel All")),
                    arrow()
                ),
                div{class_ = "opq-transfer-limit app-part", "aria-hidden"_attr = "true"}(
                    div{class_ = "script-nui-split-button", "data-dropdown"_attr = "data-dropdown"}(
                        span{
                            class_ = "script-nui-button script-nui-split-button-main",
                            "data-variant"_attr = "regular"
                        }(
                            AppParts::lineIcon(AppParts::LineIcon::Gauge),
                            span{class_ = "script-nui-split-button-label"}("Limit off")
                        ),
                        arrow()
                    )
                ),
                div{class_ = "opq-summary"}(
                    Nui::observe(rows).generate([](std::vector<SharedTransfer> const& all) {
                        return fmt::format("{} total operations", all.size());
                    })
                )
            );
            // clang-format on
        }

        static Nui::ElementRenderer tabs()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "opq-tabs app-part", "aria-hidden"_attr = "true"}(
                div{class_ = "opq-tab selected"}(span{}("Queue")),
                div{class_ = "opq-tab"}(span{}("Priority")),
                div{class_ = "opq-tab"}(span{}("Failed"), span{class_ = "opq-tab-count"}("0"))
            );
            // clang-format on
        }

        static Nui::ElementRenderer footer()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "opq-footer app-part", "aria-hidden"_attr = "true"}(
                span{class_ = "script-nui-switch"}(span{}()),
                div{class_ = "opq-unsafe-fast-label"}("Auto Remove Completed Operations"),
                span{class_ = "script-nui-switch"}(span{}()),
                div{class_ = "opq-unsafe-fast-label"}("Unsafe Fast Mode")
            );
            // clang-format on
        }
    };

    QueueExcerpt::QueueExcerpt()
        : impl_{std::make_unique<Implementation>()}
    {}
    QueueExcerpt::~QueueExcerpt() = default;

    Nui::ElementRenderer QueueExcerpt::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{class_ = "app-excerpt__panel"}(
            AppParts::tabBar({"Operation Queue", "File Tracking"}),
            div{
                class_ = "operation-queue",
                "data-paused"_attr = Nui::observe(impl_->isPaused).generate(
                    [](bool isPaused) -> std::optional<std::string> {
                        return isPaused ? std::optional<std::string>{"true"} : std::nullopt;
                    }
                )
            }(
                impl_->controls(),
                Implementation::tabs(),
                div{class_ = "opq-list"}(
                    div{class_ = "opq-regular-list opq-reorderable"}(
                        Nui::range(impl_->rows),
                        [impl = impl_.get()](long long, SharedTransfer const& transfer) -> Nui::ElementRenderer {
                            return transfer->card([impl, clicked = std::weak_ptr{transfer}]() {
                                impl->act(clicked);
                            });
                        }
                    )
                ),
                Implementation::footer()
            ),
            p{class_ = "visually-hidden", role = "status"}(impl_->announcement)
        );
        // clang-format on
    }

    void QueueExcerpt::setRunning(bool isRunning)
    {
        if (impl_->isRunning == isRunning)
            return;
        impl_->isRunning = isRunning;
        if (isRunning)
            impl_->advance();
        else
            impl_->step.stop();
    }
}
