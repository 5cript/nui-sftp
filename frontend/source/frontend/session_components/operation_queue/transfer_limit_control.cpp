#include <frontend/session_components/operation_queue/transfer_limit_control.hpp>

#include <frontend/components/svg/download.hpp>
#include <frontend/components/svg/gauge.hpp>
#include <frontend/components/svg/upload.hpp>
#include <frontend/test_injections.hpp>
#include <utility/language.hpp>

#include <script-nui-components/popover.hpp>
#include <script-nui-components/select.hpp>
#include <script-nui-components/slider.hpp>
#include <script-nui-components/split_button.hpp>
#include <script-nui-components/switch.hpp>
#include <script-nui-components/text_input.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/api/event.hpp>
#include <nui/frontend/api/mouse_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <optional>
#include <utility>
#include <vector>

namespace Snc = ScriptNuiComponents;
namespace Svgs = Components::Svg;

namespace
{
    /**
     * @brief What the popup shows of one direction.
     */
    struct Direction
    {
        Nui::Observed<int> position{TransferLimit::noLimitPosition};
        Nui::Observed<std::string> number{};
        TransferLimit::Unit unit{TransferLimit::Unit::Megabytes};
        /** @brief What the select shows, the label of the unit. */
        Nui::Observed<std::string> unitLabel{std::string{TransferLimit::label(TransferLimit::Unit::Megabytes)}};
    };

    /**
     * @brief The texts of one direction, which follow the language.
     */
    struct DirectionTexts
    {
        LanguageObservedText name;
        LanguageObservedText limit;
        LanguageObservedText unit;
    };

    std::vector<std::string> unitLabels()
    {
        std::vector<std::string> labels;
        for (const auto label : TransferLimit::unitLabels)
            labels.emplace_back(label);
        return labels;
    }

    std::vector<Snc::SliderTick> sliderTicks()
    {
        std::vector<Snc::SliderTick> result;
        for (auto const& tick : TransferLimit::ticks)
            result.push_back({.position = TransferLimit::positionOf(tick.rate), .label = std::string{tick.label}});
        result.push_back({
            .position = TransferLimit::noLimitPosition,
            .label = std::string{TransferLimit::noLimitTickLabel},
        });
        return result;
    }

    /**
     * @brief What a slider at @p position stands for, for readers of the accessibility tree.
     */
    std::string positionText(int position)
    {
        const int rate = TransferLimit::rateAt(position);
        if (rate == TransferLimit::noLimit)
            return language->get("operationQueue", "transferLimitNoLimit");
        return TransferLimit::rateText(rate);
    }
}

struct TransferLimitControl::Implementation
{
    Options options;
    TransferLimit::Limits limits{};
    Nui::Observed<bool> enabled{false};
    Nui::Observed<std::string> buttonText{};
    Nui::Observed<std::string> buttonTitle{};
    Direction download{};
    Direction upload{};
    std::vector<std::string> units{unitLabels()};
    Snc::Popover popover;
    LanguageChangeListener languageListener{};

    explicit Implementation(Options controlOptions)
        : options{std::move(controlOptions)}
        , popover{{.id = fmt::format("opq-transfer-limit-popup-{}", options.id)}, popup()}
    {
        showButton();
        languageListener = language->listenToLanguageChange(
            [this](std::string const&)
            {
                showButton();
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
    }

    /**
     * @brief Shows @p rate in the fields of @p direction, in @p unit.
     */
    static void showRate(Direction& direction, int rate, TransferLimit::Unit unit)
    {
        direction.position = TransferLimit::positionOf(rate);
        direction.number = TransferLimit::numberText(rate, unit);
        direction.unit = unit;
        direction.unitLabel = std::string{TransferLimit::label(unit)};
    }

    void showButton()
    {
        buttonText = TransferLimit::buttonText(
            limits,
            {.off = language->get("operationQueue", "transferLimitOff"), .noneSet = language->get("operationQueue", "transferLimitNoneSet")}
        );
        buttonTitle = fmt::format("{}: {}", language->get("operationQueue", "transferLimit"), buttonText.value());
    }

    void show(TransferLimit::Limits const& shown)
    {
        limits = shown;
        enabled = limits.enabled;
        showRate(download, limits.download, shownUnit(download, limits.download));
        showRate(upload, limits.upload, shownUnit(upload, limits.upload));
        showButton();
    }

    /**
     * @brief The unit for @p rate when it comes from outside: its natural one, a direction without a limit
     *        keeps the unit it has.
     */
    static TransferLimit::Unit shownUnit(Direction const& direction, int rate)
    {
        if (rate == TransferLimit::noLimit)
            return direction.unit;
        return TransferLimit::naturalUnit(rate);
    }

    void tellTheOwner() const
    {
        if (options.onChange)
            options.onChange(limits);
    }

    /**
     * @brief Takes @p rate as the limit of a direction. A limit switches the limit on, no limit leaves the switch.
     */
    void take(int& limit, int rate)
    {
        limit = rate;
        if (rate != TransferLimit::noLimit)
        {
            limits.enabled = true;
            enabled = true;
        }
        showButton();
    }

    /**
     * @brief The slider of @p direction moved: the fields and the button follow, the owner hears on release.
     */
    void slid(Direction& direction, int& limit, int position)
    {
        const int rate = TransferLimit::rateAt(position);
        const auto unit = shownUnit(direction, rate);
        direction.number = TransferLimit::numberText(rate, unit);
        direction.unit = unit;
        direction.unitLabel = std::string{TransferLimit::label(unit)};
        take(limit, rate);
    }

    /**
     * @brief The number or the unit of @p direction changed. A text that is no rate brings the old number back.
     */
    void entered(Direction& direction, int& limit)
    {
        const auto rate = TransferLimit::rateFrom(direction.number.value(), direction.unit);
        if (!rate)
        {
            direction.number = TransferLimit::numberText(limit, direction.unit);
            return;
        }
        direction.position = TransferLimit::positionOf(*rate);
        direction.number = TransferLimit::numberText(*rate, direction.unit);
        take(limit, *rate);
        tellTheOwner();
    }

    /**
     * @brief The select of @p direction chose the unit with @p label: the number stays and counts in it.
     */
    void choseUnit(Direction& direction, int& limit, std::string const& label)
    {
        const auto unit = TransferLimit::unitOf(label);
        if (!unit)
            return;
        direction.unit = *unit;
        // Without a number there is no rate the unit could change.
        if (!direction.number.value().empty())
            entered(direction, limit);
    }

    Nui::ElementRenderer directionEditor(
        Direction& direction,
        int& limit,
        Nui::ElementRenderer icon,
        DirectionTexts const& texts,
        [[maybe_unused]] std::string const& testId
    )
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            TEST_ID(testId)
            class_ = "opq-transfer-limit-direction"
        }(
            div{class_ = "opq-transfer-limit-row"}(
                span{class_ = "opq-transfer-limit-name"}(
                    std::move(icon),
                    span{}(texts.name)
                ),
                Snc::textInput({
                    .value = direction.number,
                    .attributes = {
                        TEST_ID("transfer-limit-number")
                        "inputmode"_attr = "decimal",
                        placeHolder = language->getObserved("operationQueue", "transferLimitNoLimit"),
                        "aria-label"_attr = texts.limit,
                    },
                    .onChange = [this, &direction, &limit](std::string const&, Nui::WebApi::Event const&) {
                        entered(direction, limit);
                    },
                }),
                Snc::select(Snc::SelectOptions<decltype(direction.unitLabel), decltype(units)>{
                    .activeOption = direction.unitLabel,
                    .options = units,
                    .attributes = {
                        TEST_ID("transfer-limit-unit")
                        "aria-label"_attr = texts.unit,
                    },
                    .onChange = [this, &direction, &limit](std::string const& label, Nui::WebApi::MouseEvent const&) {
                        choseUnit(direction, limit, label);
                    },
                    .makeId = []() {
                        return Nui::val::global("generateId")().as<std::string>();
                    },
                })
            ),
            Snc::slider({
                .value = direction.position,
                .min = 0,
                .max = TransferLimit::noLimitPosition,
                .attributes = {
                    TEST_ID("transfer-limit-slider")
                    "aria-label"_attr = texts.limit,
                    "aria-valuetext"_attr = Nui::observe(direction.position).generate([&direction]() {
                        return positionText(direction.position.value());
                    }),
                },
                .ticks = sliderTicks(),
                .onInput = [this, &direction, &limit](int position) {
                    slid(direction, limit, position);
                },
                .onChange = [this](int) {
                    tellTheOwner();
                },
            })
        );
        // clang-format on
    }

    Nui::ElementRenderer popup()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using namespace Nui::Attributes::Literals;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            TEST_ID("transfer-limit-popup")
            class_ = "opq-transfer-limit-popup",
            "data-enabled"_attr = enabled
        }(
            div{class_ = "opq-transfer-limit-head"}(
                span{class_ = "opq-transfer-limit-title"}(language->getObserved("operationQueue", "transferLimit")),
                Snc::switch_({
                    .isChecked = enabled,
                    .attributes = {
                        TEST_ID("transfer-limit-switch")
                        "aria-label"_attr = language->getObserved("operationQueue", "transferLimitSwitch"),
                    },
                    .onChange = [this](bool isEnabled, Nui::WebApi::MouseEvent const&) {
                        limits.enabled = isEnabled;
                        showButton();
                        tellTheOwner();
                    },
                })
            ),
            directionEditor(
                download,
                limits.download,
                Svgs::download(),
                {
                    .name = language->getObserved("operationQueue", "transferLimitDownload"),
                    .limit = language->getObserved("operationQueue", "transferLimitDownloadLimit"),
                    .unit = language->getObserved("operationQueue", "transferLimitDownloadUnit"),
                },
                "transfer-limit-download"
            ),
            directionEditor(
                upload,
                limits.upload,
                Svgs::upload(),
                {
                    .name = language->getObserved("operationQueue", "transferLimitUpload"),
                    .limit = language->getObserved("operationQueue", "transferLimitUploadLimit"),
                    .unit = language->getObserved("operationQueue", "transferLimitUploadUnit"),
                },
                "transfer-limit-upload"
            )
        );
        // clang-format on
    }
};

TransferLimitControl::TransferLimitControl(Options options)
    : impl_{std::make_unique<Implementation>(std::move(options))}
{}

TransferLimitControl::~TransferLimitControl() = default;
TransferLimitControl::TransferLimitControl(TransferLimitControl&&) = default;
TransferLimitControl& TransferLimitControl::operator=(TransferLimitControl&&) = default;

void TransferLimitControl::limits(TransferLimit::Limits const& limits)
{
    impl_->show(limits);
}

TransferLimit::Limits const& TransferLimitControl::limits() const
{
    return impl_->limits;
}

Nui::ElementRenderer TransferLimitControl::operator()()
{
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using namespace Nui::Attributes::Literals;
    using Nui::Elements::div;

    // The implementation outlives moves of the control, the renderer may too.
    auto* impl = impl_.get();

    // clang-format off
    return div{
        TEST_ID("transfer-limit")
        TEST_ATTRIBUTE("enabled", impl->enabled)
        class_ = "opq-transfer-limit"
    }(
        Snc::splitButton({
            .text = impl->buttonText,
            .icon = Svgs::gauge(),
            .attributes = {
                impl->popover.anchor(),
            },
            .mainAttributes = {
                TEST_ID("transfer-limit-button")
                impl->popover.target(),
                Nui::Attributes::title = impl->buttonTitle,
                "aria-label"_attr = impl->buttonTitle,
            },
            .dropdownAttributes = {
                impl->popover.target(),
            },
            .dropdownTitle = language->get("operationQueue", "transferLimitChange"),
            .active = impl->enabled,
        }),
        impl->popover()
    );
    // clang-format on
}
