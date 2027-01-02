#pragma once

#include <frontend/settings/atomic_setting/setting.hpp>
#include <utility/language.hpp>
#include <log/log.hpp>

#include <script-nui-components/text_input.hpp>

#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/elements/div.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/elements/input.hpp>
#include <nui/frontend/attributes/impl/attribute_factory.hpp>
#include <nui/frontend/attributes/style.hpp>
#include <nui/frontend/attributes/type.hpp>
#include <nui/frontend/attributes/max.hpp>
#include <nui/frontend/attributes/min.hpp>
#include <nui/frontend/attributes/step.hpp>
#include <nui/frontend/attributes/value.hpp>
#include <nui/frontend/attributes/pattern.hpp>
#include <nui/frontend/attributes/reference.hpp>
#include <nui/frontend/dom/basic_element.hpp>

#include <algorithm>
#include <string>
#include <sstream>
#include <cmath>
#include <iomanip>
#include <limits>
#include <memory>
#include <type_traits>

template <typename ValueType, bool Disengageable = false>
class NumberSetting : public Setting<Disengageable, ValueType>
{
  public:
    using SettingBase = Setting<Disengageable, ValueType>;

    using SettingBase::state_;
    using SettingBase::stateWithInheritance_;
    using SettingBase::onChange_;
    using SettingBase::reset;
    using SettingBase::help;
    using SettingBase::observeEngagedToBool;

    enum class NumberBase
    {
        Decimal,
        Hexadecimal,
        Octal
    };

    struct ConstructionArgs
    {
        std::optional<ValueType> minValue{std::nullopt};
        std::optional<ValueType> maxValue{std::nullopt};
        std::optional<ValueType> stepValue{std::nullopt};
        std::optional<NumberBase> numberBase{std::nullopt};
        bool asRangeType = false;
        /** @brief A value that is valid although it lies outside the range, like a 0 for no limit. */
        std::optional<ValueType> validOutsideRange{std::nullopt};
    };

    explicit NumberSetting(
        SettingIdentity identity,
        std::invocable auto&& onChange,
        std::invocable auto&& resetAction,
        ConstructionArgs&& args,
        Nui::Observed<bool>* externalDisengage = nullptr
    )
        : SettingBase(
              std::move(identity),
              std::forward<decltype(onChange)>(onChange),
              std::forward<decltype(resetAction)>(resetAction),
              externalDisengage
          )
        , args_(std::move(args))
    {}

    Nui::ElementRenderer renderRow(LanguageObservedText labelText) override
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::input;

        // clang-format off
        return div{}(
            SettingBase::label(std::forward<decltype(labelText)>(labelText)),
            div{
                class_ = "number-input-container"
            }(
                [this]() -> Nui::ElementRenderer {
                    if (args_.asRangeType)
                        return div{class_ = "setting-number-range-container"}(state_);
                    return Nui::nil();
                }(),
                inputElement()
            ),
            reset(),
            help()
        );
        // clang-format on
    }

  protected:
    void discardInvalidInput() override
    {
        SettingBase::discardInvalidInput();
        if (const auto input = input_.lock())
            input->val().template call<void>("setCustomValidity", std::string{});
    }

  private:
    /**
     * @brief Wide enough to hold an input that ValueType cannot, and never a character type.
     */
    using ParsedType = std::conditional_t<std::is_floating_point_v<ValueType>, ValueType, long long>;

    /**
     * @brief The number the text stands for, nothing when it is not a number as a whole.
     */
    std::optional<ParsedType> parseValue(std::string const& text) const
    {
        const auto base = args_.numberBase.value_or(NumberBase::Decimal);
        const auto hasOctalPrefix = base == NumberBase::Octal && (text.starts_with("0o") || text.starts_with("0O"));

        std::istringstream stream{hasOctalPrefix ? text.substr(2) : text};
        if (base == NumberBase::Octal)
            stream >> std::oct;
        else if (base == NumberBase::Hexadecimal)
            stream >> std::hex;

        ParsedType result{};
        if (!(stream >> result))
            return std::nullopt;
        if (!stream.eof() && !(stream >> std::ws).eof())
            return std::nullopt;
        if constexpr (std::is_floating_point_v<ParsedType>)
        {
            if (!std::isfinite(result))
                return std::nullopt;
        }
        return result;
    }

    std::string /* empty is all valid */ checkValidity(std::string const& value)
    {
        const auto number = parseValue(value);
        if (!number)
            return language->get("settings", "numberSetting", "validationErrorNotANumber");

        const auto parsed = *number;
        const auto minValue = args_.minValue.value_or(std::numeric_limits<ValueType>::lowest());
        const auto maxValue = args_.maxValue.value_or(std::numeric_limits<ValueType>::max());

        if (args_.validOutsideRange && parsed == static_cast<ParsedType>(*args_.validOutsideRange))
            return {};
        if (parsed < static_cast<ParsedType>(minValue))
            return fmt::format(
                fmt::runtime(language->get("settings", "numberSetting", "validationErrorTooSmall")),
                valueToString(minValue)
            );
        if (parsed > static_cast<ParsedType>(maxValue))
            return fmt::format(
                fmt::runtime(language->get("settings", "numberSetting", "validationErrorTooLarge")),
                valueToString(maxValue)
            );
        if constexpr (!std::is_floating_point_v<ValueType>)
        {
            const auto step = static_cast<ParsedType>(args_.stepValue.value_or(1));
            if (step > 0 && (parsed - args_.minValue.value_or(0)) % step != 0)
                return fmt::format(
                    fmt::runtime(language->get("settings", "numberSetting", "validationErrorStep")),
                    valueToString(static_cast<ValueType>(step))
                );
        }
        return {};
    }

    /**
     * @brief Tells the input element whether its text is valid, which marks it and is what checkValidity reads.
     */
    void updateValidity(Nui::val input)
    {
        input.call<void>("setCustomValidity", checkValidity(input["value"].as<std::string>()));
    }

    /**
     * @brief The number as the input takes it, with the prefix of its base.
     */
    std::string valueToString(ValueType value) const
    {
        if constexpr (std::is_integral_v<ValueType>)
        {
            if (args_.numberBase == NumberBase::Hexadecimal)
                return fmt::format("0x{:x}", value);
            if (args_.numberBase == NumberBase::Octal)
                return fmt::format("0{:03o}", value);
        }
        return std::to_string(value);
    }

    Nui::ElementRenderer inputElement()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::input;

        std::string type = "text";
        std::optional<std::string> validationPattern;
        if (args_.numberBase)
        {
            switch (*args_.numberBase)
            {
                case NumberBase::Decimal:
                    type = "number";
                    break;
                case NumberBase::Hexadecimal:
                    type = "text";
                    validationPattern = "0[xX][0-9a-fA-F]+";
                    break;
                case NumberBase::Octal:
                    type = "text";
                    validationPattern = "(0[0-7]+)|(0[oO][0-7]+)";
                    break;
            }
        }
        // TODO: Reintroduce
        // if (args_.asRangeType)
        //     type = "range";

        ScriptNuiComponents::TextInputOptions options{
            .value = stateWithInheritance_,
            .attributes =
                {
                    reference = input_,
                    observeEngagedToBool(disabled),
                    pattern = validationPattern,
                    onKeyUp =
                        [this](Nui::WebApi::KeyboardEvent event)
                    {
                        updateValidity(event.target());
                        event.target().call<void>("reportValidity");
                    },
                    Nui::Attributes::type = type,
                },
            .onChange =
                [this, type](auto const& state, Nui::WebApi::Event const& event)
            {
                const auto number = parseValue(state);
                // A pasted value or a spin button comes without a key.
                updateValidity(event.target());
                this->valueIsValid_ = event.target().call<bool>("checkValidity");
                if (this->valueIsValid_ && number)
                    this->value(static_cast<ValueType>(*number));
                onChange_();
            },
            .dontUpdateValue = true,
        };
        if (args_.numberBase == NumberBase::Hexadecimal || args_.numberBase == NumberBase::Octal)
        {
            options.value = observe(stateWithInheritance_)
                                .generate(
                                    [this](ValueType const& value)
                                    {
                                        return valueToString(value);
                                    }
                                );
        }
        return ScriptNuiComponents::textInput(std::move(options));
    }

  private:
    ConstructionArgs args_;
    std::weak_ptr<Nui::Dom::BasicElement> input_{};
};