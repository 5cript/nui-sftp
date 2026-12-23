#pragma once

#include <script-nui-components/state_transformers/text_node.hpp>
#include <script-nui-components/style_variant.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <functional>
#include <vector>

/**
 * @brief A notice about a setting's value, shown while the value is above a threshold.
 */
struct SettingNotice
{
    /**
     * @brief The notice shows while the value is above this.
     */
    int above;

    /**
     * @brief The style of the notice's message strip.
     */
    ScriptNuiComponents::StyleVariant styleVariant;

    /**
     * @brief Makes the notice's text, which follows the language.
     */
    std::function<Nui::StateTransformer<ScriptNuiComponents::StateTransformers::TextNode>()> text;
};

/**
 * @brief A message strip across the whole width of a settings group, placed right after the setting it is about.
 *        It shows the notice with the highest threshold that @p value is above, and nothing while it is above none.
 *
 * @param value The setting's value. Must outlive the rendered element.
 * @param notices The notices, in any order.
 */
Nui::ElementRenderer settingNotice(Nui::Observed<int>& value, std::vector<SettingNotice> notices);

/**
 * @brief Like the other settingNotice(), for a notice that always shows.
 */
Nui::ElementRenderer settingNotice(
    ScriptNuiComponents::StyleVariant styleVariant,
    Nui::StateTransformer<ScriptNuiComponents::StateTransformers::TextNode> text
);
