#include <frontend/opening/operation_card.hpp>

#include <frontend/browser.hpp>
#include <frontend/opening/app_parts.hpp>

#include <script-nui-components/progress_bar.hpp>
#include <ui5-sap-icons/icons/drill-up.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <utility>

namespace NuiSftpPage::Opening
{
    namespace
    {
        // As the app writes it: steps of 1024, and two places for the unit of plain bytes.
        std::string speedText(double bytesPerSecond)
        {
            if (bytesPerSecond < 1000.0)
                return fmt::format("{:.0f}  B/s", bytesPerSecond);
            constexpr double step = 1024.0;
            if (bytesPerSecond < 1000.0 * 1000.0)
                return fmt::format("{:.2f} KB/s", bytesPerSecond / step);
            if (bytesPerSecond < 1000.0 * 1000.0 * 1000.0)
                return fmt::format("{:.2f} MB/s", bytesPerSecond / (step * step));
            return fmt::format("{:.2f} GB/s", bytesPerSecond / (step * step * step));
        }

        std::string nameOf(Operation const& operation)
        {
            return operation.from.substr(operation.from.rfind('/') + 1u);
        }

        std::string cardClass(OperationCard::State state)
        {
            switch (state)
            {
                case OperationCard::State::Completed:
                    return "opq-card opq-card-gridspan opq-completed";
                case OperationCard::State::Canceled:
                    return "opq-card opq-card-gridspan opq-canceled";
                case OperationCard::State::Running:
                    break;
            }
            return "opq-card opq-card-gridspan opq-running";
        }

        Nui::ElementRenderer cancelButtons(std::string const& name, std::function<void()> const& onAction)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return span{class_ = "opq-cancel-split"}(
                button{
                    class_ = "opq-cancel-main",
                    type = "button",
                    "aria-label"_attr = fmt::format("Cancel {}", name),
                    onClick = onAction
                }(
                    AppParts::lineIcon(AppParts::LineIcon::Cancel),
                    span{class_ = "opq-cancel-label"}("Cancel")
                ),
                span{class_ = "opq-cancel-more app-part", "aria-hidden"_attr = "true"}(Ui5Icons::slim_arrow_down())
            );
            // clang-format on
        }

        Nui::ElementRenderer removeButton(std::string const& name, std::function<void()> const& onAction)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return button{
                class_ = "opq-dismiss-btn",
                type = "button",
                "aria-label"_attr = fmt::format("Remove {} from list", name),
                onClick = onAction,
            }(AppParts::lineIcon(AppParts::LineIcon::Delete));
        }
    }

    struct OperationCard::Implementation
    {
        std::shared_ptr<Nui::Observed<std::int64_t>> current{std::make_shared<Nui::Observed<std::int64_t>>(0)};
        std::shared_ptr<Nui::Observed<std::int64_t>> maximum{std::make_shared<Nui::Observed<std::int64_t>>(1)};
        Nui::Observed<Operation> operation{};
        Nui::Observed<State> state{State::Running};
        Nui::Observed<std::string> count{};
        Nui::Observed<std::string> speed{};
        Nui::val actions{Nui::val::undefined()};
        Browser::Timer focusLater{};

        // The focus would be lost with the button that had it.
        void keepFocus()
        {
            auto const active = Nui::val::global("document")["activeElement"];
            if (!actions.call<bool>("contains", active))
                return;
            focusLater.start(
                std::chrono::milliseconds{0},
                [this]()
                {
                    auto const button = actions.call<Nui::val>("querySelector", std::string{"button"});
                    if (button.isNull())
                        return;
                    auto options = Nui::val::object();
                    options.set("preventScroll", true);
                    button.call<void>("focus", options);
                }
            );
        }

        std::string note() const
        {
            if (state.value() != State::Canceled)
                return {};
            auto const percent =
                100.0 * static_cast<double>(current->value()) / static_cast<double>(operation.value().size);
            return fmt::format(
                "Cancelled at {:.0f} %{}", percent, operation.value().isUpload ? "" : ", partial files deleted"
            );
        }

        Nui::ElementRenderer facts()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            auto const observedOperation = Nui::observe(operation);
            // clang-format off
            return div{}(
                div{class_ = "opq-transfer-route"}(
                    span{class_ = "opq-route-segment"}(
                        observedOperation.generate([](Operation const& shown) { return shown.from; })
                    ),
                    span{class_ = "opq-route-arrow"}(AppParts::lineIcon(AppParts::LineIcon::Arrow)),
                    span{class_ = "opq-route-segment"}(
                        observedOperation.generate([](Operation const& shown) { return shown.into; })
                    )
                ),
                div{
                    class_ = "opq-status-text opq-status-count",
                    "hidden"_attr = observedOperation.generate([](Operation const& shown) { return shown.fileCount <= 1; })
                }(count),
                div{
                    class_ = observedOperation.generate([](Operation const& shown) -> std::string {
                        return shown.fileCount > 1 ? "opq-status-text opq-status-speed" : "opq-bytes-per-second";
                    })
                }(speed)
            );
            // clang-format on
        }
    };

    OperationCard::OperationCard(Operation operation)
        : impl_{std::make_unique<Implementation>()}
    {
        show(std::move(operation));
    }
    OperationCard::~OperationCard() = default;

    Nui::ElementRenderer OperationCard::operator()(std::function<void()> onAction)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{class_ = Nui::observe(impl_->state).generate(cardClass)}(
            div{class_ = "op-kick-up app-part", "aria-hidden"_attr = "true"}(Ui5Icons::drill_up()),
            div{}(
                Nui::observe(impl_->operation),
                [](Operation const& shown) -> Nui::ElementRenderer {
                    return AppParts::lineIcon(
                        shown.isUpload ? AppParts::LineIcon::Upload : AppParts::LineIcon::Download
                    );
                }
            ),
            div{
                class_ = Nui::observe(impl_->operation).generate([](Operation const& shown) -> std::string {
                    return shown.fileCount > 1 ? "opq-body opq-bulk" : "opq-body opq-single";
                })
            }(
                impl_->facts(),
                ScriptNuiComponents::progressBar({
                    .current = impl_->current,
                    .maximum = impl_->maximum,
                    .textMode = ScriptNuiComponents::ProgressBarTextMode::Bytes,
                    .height = "11px",
                }),
                div{class_ = "opq-note"}(
                    Nui::observe(impl_->state).generate([impl = impl_.get()](State) {
                        return impl->note();
                    })
                )
            ),
            div{class_ = "opq-actions", reference.onMaterialize([impl = impl_.get()](Nui::val element) {
                impl->actions = element;
            })}(
                Nui::observe(impl_->state),
                [impl = impl_.get(), onAction = std::move(onAction)](State state) -> Nui::ElementRenderer {
                    auto const name = nameOf(impl->operation.value());
                    if (state != State::Running)
                        return removeButton(name, onAction);
                    return cancelButtons(name, [impl, onAction]() {
                        impl->keepFocus();
                        onAction();
                    });
                }
            )
        );
        // clang-format on
    }

    void OperationCard::show(Operation operation)
    {
        *impl_->maximum = operation.size;
        impl_->operation = std::move(operation);
        impl_->state.assignChecked(State::Running);
        advance(0, 0.0);
    }

    void OperationCard::advance(std::int64_t bytes, double bytesPerSecond)
    {
        auto const& operation = impl_->operation.value();
        auto const isComplete = bytes >= operation.size;
        impl_->current->assignChecked(std::min(bytes, operation.size));
        impl_->speed.assignChecked(speedText(isComplete ? 0.0 : bytesPerSecond));
        if (operation.fileCount > 1)
        {
            auto const share =
                static_cast<double>(std::min(bytes, operation.size)) / static_cast<double>(operation.size);
            auto const finished = static_cast<int>(share * operation.fileCount);
            impl_->count.assignChecked(fmt::format("{}/{}", finished, operation.fileCount));
        }
        if (isComplete)
            impl_->state.assignChecked(State::Completed);
    }

    void OperationCard::cancel()
    {
        if (impl_->state.value() == State::Running)
            impl_->state = State::Canceled;
    }

    OperationCard::State OperationCard::state() const
    {
        return impl_->state.value();
    }

    std::int64_t OperationCard::bytes() const
    {
        return impl_->current->value();
    }

    Operation const& OperationCard::operation() const
    {
        return impl_->operation.value();
    }
}
