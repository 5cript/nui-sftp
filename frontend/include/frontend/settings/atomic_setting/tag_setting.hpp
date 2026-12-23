#pragma once

#include <frontend/settings/atomic_setting/setting.hpp>
#include <frontend/settings/tag_entries.hpp>

#include <script-nui-components/tag_box.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/attributes/impl/attribute_factory.hpp>
#include <nui/frontend/elements/div.hpp>

#include <concepts>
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
     * @param placeholder Shown in the field for the next tag.
     */
    TagSetting(
        SettingIdentity identity,
        std::invocable auto&& onChange,
        std::invocable auto&& resetAction,
        std::string placeholder
    )
        : SettingBase{
              std::move(identity),
              std::forward<decltype(onChange)>(onChange),
              std::forward<decltype(resetAction)>(resetAction)
          }
        , tagBox_{{
              .placeholder = std::move(placeholder),
              .onChange =
                  [this](ListType const& tags)
              {
                  this->value(tagEntriesOf(tags));
                  onChange_();
              },
          }}
        , stateListener_{Nui::smartListen(
              stateWithInheritance_,
              [this](ListType const& list)
              {
                  if (tagBox_.tags() == list)
                      return;
                  tagBox_.tags(list);
                  // Runs after the event processing, so the new tags need a flush of their own.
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
            tagBox_({observeEngagedToBool("inert"_attr)}),
            reset(),
            help()
        );
        // clang-format on
    }

  private:
    ScriptNuiComponents::TagBox tagBox_;
    Nui::ListenRemover<Nui::Observed<ListType>> stateListener_;
};
