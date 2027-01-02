#pragma once

#include <frontend/classes.hpp>
#include <frontend/settings/addressable_setting.hpp>
#include <frontend/settings/search/setting_identity.hpp>
#include <frontend/settings/search/settings_search_index.hpp>
#include <frontend/settings/update_settings_page.hpp>
#include <utility/language.hpp>
#include <ids/id.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <traits/functions.hpp>

#include <frontend/svgs/refresh.hpp>
#include <frontend/svgs/question-mark.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/text_input.hpp>
#include <script-nui-components/switch.hpp>
#include <script-nui-components/style_variant.hpp>

#include <nui/frontend/api/console.hpp>
#include <nui/frontend/attributes/impl/attribute_factory.hpp>
#include <nui/frontend/attributes/reference.hpp>
#include <nui/frontend/attributes/id.hpp>
#include <nui/frontend/attributes/class.hpp>
#include <nui/frontend/attributes/style.hpp>
#include <nui/frontend/attributes/type.hpp>
#include <nui/frontend/attributes/checked.hpp>
#include <nui/frontend/attributes/on_click.hpp>
#include <nui/frontend/attributes/alt.hpp>
#include <nui/frontend/attributes/disabled.hpp>
#include <nui/frontend/elements/div.hpp>
#include <nui/frontend/elements/span.hpp>
#include <nui/frontend/elements/input.hpp>
#include <nui/frontend/elements/button.hpp>
#include <nui/frontend/elements/fragment.hpp>

#include <log/log.hpp>

#include <concepts>
#include <optional>
#include <utility>
#include <vector>

template <bool Disengageable, typename ValueT>
class Setting
{
  public:
    enum class InheritanceStatus
    {
        NoAncestor,
        AncestorEngaged,
        AncestorDisengaged
    };

    using ValueType = ValueT;
    using OutfacingValueType = std::conditional_t<Disengageable, std::optional<ValueType>, ValueType>;

    /**
     * @brief Constructs the setting and registers it in the settings search for its whole lifetime.
     *
     * @param identity Where the setting lives and which language keys describe it.
     * @param externalDisengage While false the setting cannot be edited or switched on, only switched off.
     */
    Setting(
        SettingIdentity identity,
        std::invocable auto&& onChange,
        std::invocable auto&& resetAction,
        Nui::Observed<bool>* externalDisengage = nullptr
    )
        : identity_{std::move(identity)}
        , registration_{identity_}
        , state_{identity_.eventContext()}
        , inheritedState_{identity_.eventContext()}
        , stateWithInheritance_{identity_.eventContext()}
        , effectiveValue_{identity_.eventContext()}
        , engaged_{identity_.eventContext(), !Disengageable}
        , onChange_{std::forward<decltype(onChange)>(onChange)}
        , resetAction_{std::forward<decltype(resetAction)>(resetAction)}
        , externalDisengage_{externalDisengage}
        , helpText_{identity_.observedHelpText()}
        , inheritanceStatus_{identity_.eventContext(), InheritanceStatus::NoAncestor}
    {
        if (!onChange_)
        {
            Log::error("Setting: Invalid onChange callable provided.");
            throw std::invalid_argument("Setting: Invalid onChange callable provided.");
        }
        if (!resetAction_)
        {
            Log::error("Setting: Invalid resetAction callable provided.");
            throw std::invalid_argument("Setting: Invalid resetAction callable provided.");
        }
    }
    virtual ~Setting() = default;
    Setting(Setting const&) = delete;
    Setting(Setting&&) = delete;
    Setting& operator=(Setting const&) = delete;
    Setting& operator=(Setting&&) = delete;

    /**
     * @brief Renders the setting row with its label, addressable by its html id, and makes it searchable.
     *
     * @param attributes For the element around the row, like a style that hides it.
     */
    Nui::ElementRenderer operator()(std::vector<Nui::Attribute> attributes = {})
    {
        registration_.markRendered();
        return addressableSetting(identity_.htmlId(), renderRow(identity_.observedLabel()), std::move(attributes));
    }

    SettingIdentity const& identity() const
    {
        return identity_;
    }

    Nui::Observed<ValueType>& state()
    {
        return state_;
    }

    virtual void value(ValueType const& value)
    {
        if constexpr (Disengageable)
        {
            engaged_ = true;
        }
        state_ = value;
        updateStateWithInheritance();
    }
    virtual OutfacingValueType value() const
    {
        if constexpr (Disengageable)
        {
            if (isEngaged())
                return state_.value();
            return std::nullopt;
        }
        else
        {
            return state_.value();
        }
    }
    /**
     * @brief Loads a value, or disengages the setting and clears its value for nullopt.
     */
    virtual void value(std::optional<ValueType> const& value)
    {
        engaged_ = value.has_value();
        if (value)
        {
            this->value(*value);
            return;
        }
        state_ = fallback_.value_or(ValueType{});
        updateStateWithInheritance();
    }
    /**
     * @brief The value an unset setting stands for. It is shown while the setting is not set and nothing is
     *        inherited, and it is the value the setting starts with when it is engaged.
     */
    void fallback(ValueType value)
    {
        fallback_ = std::move(value);
        if (!engaged_.value())
            state_ = *fallback_;
        updateStateWithInheritance();
    }
    /**
     * @brief Shows the value the setting has now, in place of any input.
     */
    void updateStateWithInheritance()
    {
        discardInvalidInput();
        effectiveValue_ = [this]() -> std::optional<ValueType>
        {
            if (engaged_.value())
                return state_.value();
            if (inheritanceStatus_.value() == InheritanceStatus::AncestorEngaged)
                return inheritedState_.value();
            return std::nullopt;
        }();
        stateWithInheritance_ = effectiveValue_.value().value_or(fallback_.value_or(state_.value()));
    }

    /**
     * @brief The value in effect: the own one while set, else the inherited one, nothing without either.
     */
    Nui::Observed<std::optional<ValueType>>& effectiveValue()
    {
        return effectiveValue_;
    }
    Nui::Observed<std::optional<ValueType>> const& effectiveValue() const
    {
        return effectiveValue_;
    }

    InheritanceStatus inheritanceStatus() const
    {
        return inheritanceStatus_.value();
    }
    void inheritanceStatus(InheritanceStatus status)
    {
        inheritanceStatus_ = status;
    }

    bool isEngaged() const
    {
        if constexpr (Disengageable)
            return engaged_.value();
        else
            return true;
    }
    void inherit(std::optional<ValueType> const& value)
    {
        inheritedState_ = value;
        if (value)
        {
            inheritanceStatus(InheritanceStatus::AncestorEngaged);
        }
        else
        {
            inheritanceStatus(InheritanceStatus::AncestorDisengaged);
        }
        updateStateWithInheritance();
    }
    void inherit(ValueType const&) = delete;
    // As opposed to inherit(value), because this is intentional:
    void inheritValue(ValueType const& value)
    {
        inheritedState_ = value;
        inheritanceStatus(InheritanceStatus::AncestorEngaged);
        updateStateWithInheritance();
    }

    auto observeEngagedToBool(auto&& prop)
    {
        if (externalDisengage_)
        {
            return prop = observe(engaged_, *externalDisengage_)
                              .generate(
                                  [](bool engaged, bool externalDisengage)
                                  {
                                      return !engaged || !externalDisengage;
                                  }
                              );
        }
        // Trick to arrive at same return type. To solve this we would need to turn it upside down and apply to an
        // element.
        return prop = observe(engaged_).generate(
                   [](bool engaged)
                   {
                       return !engaged;
                   }
               );
    }

    /**
     * @brief The attributes of the switch, which is disabled while it could only switch on what cannot be set.
     */
    std::vector<Nui::Attribute> switchAttributes()
    {
        using namespace Nui::Attributes;

        if (!externalDisengage_)
            return {};
        return {
            disabled = observe(engaged_, *externalDisengage_)
                .generate(
                    [](bool engaged, bool externalDisengage)
                    {
                        return !engaged && !externalDisengage;
                    }
                )
        };
    }

    Nui::ElementRenderer label(auto&& label)
    {
        using namespace Nui::Attributes;
        using namespace Nui::Elements;
        using Nui::Elements::div;
        using Nui::Elements::span;

        if constexpr (!Disengageable)
        {
            return div{class_ = "setting-fixed"}(span{
                style = "color: var(--color); margin-right: 10px", "showColon"_prop = true
            }(std::forward<decltype(label)>(label)));
        }
        else
        {
            return Nui::Elements::fragment(
                ScriptNuiComponents::switch_({
                    .isChecked = engaged_,
                    .attributes = switchAttributes(),
                    .onChange =
                        [this](bool, Nui::WebApi::MouseEvent const&)
                    {
                        Nui::WebApi::Console::log(
                            "Setting: Engaged state changed to {}, triggering onChange.", engaged_.value()
                        );
                        updateStateWithInheritance();
                        onChange_();
                    },
                }),
                div{class_ = "setting-disengageable"}(
                    span{
                        style = "color: var(--color); margin-right: 10px", "showColon"_prop = true
                    }(std::forward<decltype(label)>(label)),
                    span{
                        style = "color: var(--subdued-text);",
                    }(observe(engaged_, inheritanceStatus_)
                            .generate(
                                [](bool engaged, InheritanceStatus status)
                                {
                                    if (!engaged)
                                    {
                                        switch (status)
                                        {
                                            case InheritanceStatus::NoAncestor:
                                            case InheritanceStatus::AncestorDisengaged:
                                                return language->get("settings", "setting", "settingInactive");
                                            case InheritanceStatus::AncestorEngaged:
                                                return language->get("settings", "setting", "settingInherits");
                                        }
                                    }
                                    else
                                    {
                                        switch (status)
                                        {
                                            case InheritanceStatus::NoAncestor:
                                            case InheritanceStatus::AncestorDisengaged:
                                                return language->get("settings", "setting", "settingActive");
                                            case InheritanceStatus::AncestorEngaged:
                                                return language->get("settings", "setting", "settingOverrides");
                                        }
                                    }
                                }
                            ))
                )
            );
        }
    }

    Nui::ElementRenderer reset()
    {
        using namespace Nui::Attributes;
        using namespace Nui::Elements;
        using namespace std::string_literals;

        return ScriptNuiComponents::button({
            .text = ""s,
            .icon = GeneratedSvgs::refresh(),
            .attributes =
                {alt = language->getObserved("settings", "setting", "resetToDefaultValue"),
                    onClick =
                        [this]()
                    {
                        resetAction_();
                    }},
            .styleVariant = ScriptNuiComponents::StyleVariant::Transparent,
        });
    }

    Nui::ElementRenderer help()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using namespace std::string_literals;

        const auto idString = Ids::generateId().id();

        return ScriptNuiComponents::button({
            .text = ""s,
            .icon = GeneratedSvgs::questionmark(),
            .attributes =
                {alt = helpText_,
                    onClick =
                        [this]()
                    {
                        // TODO: Replace with proper popover instead of alert
                        Nui::val::global("alert")(helpText_.value());
                    }},
            .styleVariant = ScriptNuiComponents::StyleVariant::Transparent,
        });
    }

    bool valueIsValid() const
    {
        return valueIsValid_;
    }

  protected:
    void updatePage()
    {
        updateSettingsPage(identity_.eventContext());
    }

    /**
     * @brief Renders the row of the concrete setting kind.
     *
     * @param labelText The translated label.
     */
    virtual Nui::ElementRenderer renderRow(LanguageObservedText labelText) = 0;

    /**
     * @brief Forgets that the last input was invalid, because the setting shows its own value again.
     */
    virtual void discardInvalidInput()
    {
        valueIsValid_ = true;
    }

    SettingIdentity identity_;
    SettingsSearchIndex::Registration registration_;
    Nui::Observed<ValueType> state_;
    Nui::Observed<std::optional<ValueType>> inheritedState_;
    Nui::Observed<ValueType> stateWithInheritance_;
    Nui::Observed<std::optional<ValueType>> effectiveValue_;
    Nui::Observed<bool> engaged_;
    std::optional<ValueType> fallback_{};
    std::function<void()> onChange_;
    std::function<void()> resetAction_;
    Nui::Observed<bool>* externalDisengage_;
    LanguageObservedText helpText_;
    Nui::Observed<InheritanceStatus> inheritanceStatus_;
    bool valueIsValid_{true};
};

template <typename ValueType>
class Setting<true, std::optional<ValueType>> : public Setting<true, ValueType>
{};

template <typename ValueType>
class Setting<false, std::optional<ValueType>> : public Setting<true, ValueType>
{};