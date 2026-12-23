#pragma once

#include <frontend/settings/atomic_setting/setting.hpp>
#include <frontend/settings/tag_entries.hpp>

#include <script-nui-components/tag_box.hpp>

#include <utility/language.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/attributes/impl/attribute_factory.hpp>
#include <nui/frontend/elements/div.hpp>

#include <concepts>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief A list of short texts, edited as tags. A text with commas becomes one tag per part.
 */
template <bool Disengageable = false>
class TagSetting : public Setting<Disengageable, std::vector<std::string>>
{
  public:
    using ListType = std::vector<std::string>;
    using SettingBase = Setting<Disengageable, ListType>;

    using SettingBase::help;
    using SettingBase::observeEngagedToBool;
    using SettingBase::onChange_;
    using SettingBase::reset;
    using SettingBase::stateWithInheritance_;

    /**
     * @param placeholder Shown in the field for the next tag, asked for again when the language changes.
     */
    TagSetting(
        SettingIdentity identity,
        std::invocable auto&& onChange,
        std::invocable auto&& resetAction,
        std::function<std::string()> placeholder
    )
        : SettingBase{
              std::move(identity),
              std::forward<decltype(onChange)>(onChange),
              std::forward<decltype(resetAction)>(resetAction)
          }
        , placeholder_{std::move(placeholder)}
        , tagBox_{makeTagBox({})}
        , stateListener_{Nui::smartListen(
              stateWithInheritance_,
              [this](ListType const& list)
              {
                  if (tagBox_.value()->tags() == list)
                      return;
                  tagBox_.value()->tags(list);
                  // Runs after the event processing, so the new tags need a flush of their own.
                  Nui::globalEventContext.executeActiveEventsImmediately();
              }
          )}
        , languageListener_{language->listenToLanguageChange(
              [this](std::string const&)
              {
                  // The component takes its placeholder once. The old one lives on until the page shows the new one.
                  replacedTagBox_ = tagBox_.value();
                  tagBox_ = makeTagBox(replacedTagBox_->tags());
                  Nui::globalEventContext.executeActiveEventsImmediately();
              }
          )}
    {}

    Nui::ElementRenderer renderRow(LanguageObservedText labelText) override
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{}(
            SettingBase::label(std::move(labelText)),
            div{}(
                observe(tagBox_).generate([this](std::shared_ptr<ScriptNuiComponents::TagBox> const& tagBox) {
                    return (*tagBox)({observeEngagedToBool("inert"_attr)});
                })
            ),
            reset(),
            help()
        );
        // clang-format on
    }

  private:
    std::shared_ptr<ScriptNuiComponents::TagBox> makeTagBox(ListType tags)
    {
        return std::make_shared<ScriptNuiComponents::TagBox>(ScriptNuiComponents::TagBox::Options{
            .initialTags = std::move(tags),
            .placeholder = placeholder_(),
            .onChange =
                [this](ListType const& changed)
            {
                this->value(tagEntriesOf(changed));
                onChange_();
            },
        });
    }

    std::function<std::string()> placeholder_;
    std::shared_ptr<ScriptNuiComponents::TagBox> replacedTagBox_{};
    Nui::Observed<std::shared_ptr<ScriptNuiComponents::TagBox>> tagBox_;
    Nui::ListenRemover<Nui::Observed<ListType>> stateListener_;
    LanguageChangeListener languageListener_;
};
