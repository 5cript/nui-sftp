#include <frontend/settings/setting_group.hpp>
#include <frontend/test_injections.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/select.hpp>
#include <frontend/svgs/add.hpp>
#include <frontend/svgs/delete.hpp>
#include <frontend/svgs/navigation-right-arrow.hpp>
#include <frontend/svgs/navigation-down-arrow.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <frontend/classes.hpp>

#include <algorithm>

namespace Snc = ScriptNuiComponents;
using namespace std::string_literals;

Nui::ElementRenderer group(SettingGroupParameters&& params)
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        auto groupKeyContainer = [currentGroupKey = params.currentGroupKey,
                                     inheritanceBehavior = params.inheritanceBehavior,
                                     groupKeys = params.groupKeys,
                                     addGroup = params.addGroup,
                                     removeGroup = params.removeGroup,
                                     onChangeGroup = params.onChangeGroup]() -> Nui::ElementRenderer
        {
            if (!currentGroupKey)
                return Nui::nil();

            auto addGroupButton = [inheritanceBehavior, currentGroupKey, groupKeys, addGroup]() -> Nui::ElementRenderer
            {
                if (inheritanceBehavior != SettingGroupParameters::InheritanceBehavior::Inheritable)
                    return Nui::nil();

                return Snc::button({
                    .icon = GeneratedSvgs::add(),
                    .attributes =
                        {
                            TEST_ID("add-option-group")
                            onClick =
                                [currentGroupKey, groupKeys, addGroup]()
                            {
                                if (!addGroup)
                                {
                                    Log::error("Add group function not set.");
                                    return;
                                }
                                addGroup(*currentGroupKey, *groupKeys);
                            },
                        },
                    .styleVariant = Snc::StyleVariant::Primary,
                });
            };

            auto removeGroupButton =
                [inheritanceBehavior, currentGroupKey, groupKeys, removeGroup]() -> Nui::ElementRenderer
            {
                if (inheritanceBehavior != SettingGroupParameters::InheritanceBehavior::Inheritable)
                    return Nui::nil();

                return Snc::button({
                    .icon = GeneratedSvgs::delete_(),
                    .attributes =
                        {
                            TEST_ID("remove-option-group")
                            onClick =
                                [currentGroupKey, groupKeys, removeGroup]()
                            {
                                if (!removeGroup)
                                {
                                    Log::error("Remove group function not set.");
                                    return;
                                }
                                removeGroup(*currentGroupKey, *groupKeys);
                            },
                        },
                    .styleVariant = Snc::StyleVariant::Danger,
                });
            };

            return div{
                class_ = "settings-group-key-container"
            }(Nui::Elements::span{}(language->getObserved("settings", "groupKey")),
                Snc::select(
                    Snc::SelectOptions<decltype(*currentGroupKey), decltype(*groupKeys)>{
                        .activeOption = *currentGroupKey,
                        .options = *groupKeys,
                        .attributes =
                            {
                                TEST_ID("option-group-select")
                                disabled = observe(*groupKeys)
                                    .generate(
                                        [](std::vector<std::string> const& keys)
                                        {
                                            return keys.empty();
                                        }
                                    ),
                            },
                        .onChange =
                            [currentGroupKey, groupKeys, inheritanceBehavior, onChangeGroup](
                                auto const& newValue, Nui::WebApi::MouseEvent const&
                            )
                        {
                            if (!onChangeGroup)
                            {
                                Log::error("Group key change onChangeGroup function not set.");
                                return;
                            }
                            onChangeGroup(*currentGroupKey, newValue, *groupKeys, inheritanceBehavior);
                        },
                        .activeRenderer = [](auto const& option) -> Nui::ElementRenderer
                        {
                            return Nui::Elements::span{}(
                                observe(option.get()),
                                [](std::optional<std::string> const& value) -> std::string
                                {
                                    if (!value)
                                        return "</>";
                                    return *value;
                                }
                            );
                        },
                        .makeId =
                            []()
                        {
                            return Nui::val::global("generateId")().as<std::string>();
                        },
                        .dontUpdateValue = true
                    }
                ),
                addGroupButton(),
                removeGroupButton());
        };

        auto makeSessionTypeFilteredDiv =
            [engineTypeFilter = params.engineTypeFilter, engineTypeFilterValues = params.engineTypeFilterValues]()
        {
            if (engineTypeFilter)
            {
                return div{
                    class_ = "settings-group",
                    style = observe(*engineTypeFilter)
                        .generate(
                            [engineTypeFilterValues](Persistence::TerminalEngineType type)
                            {
                                const bool shown =
                                    std::find(engineTypeFilterValues.begin(), engineTypeFilterValues.end(), type) !=
                                    engineTypeFilterValues.end();
                                return shown ? "" : "display: none;";
                            }
                        ),
                };
            }
            return div{
                class_ = "settings-group",
            };
        };

        // clang-format off
        return makeSessionTypeFilteredDiv()(
            div{
                TEST_ID("settings-group-header")
                TEST_ATTRIBUTE("collapsed", params.isCollapsed)
                class_ = observe(params.isCollapsed).generate([](bool isCollapsed) {
                    return classes("settings-group-header", isCollapsed ? "collapsed" : "uncollapsed");
                }),
                onClick = [&isCollapsed = params.isCollapsed](){
                    isCollapsed = !*isCollapsed;
                }
            }(
                span{class_ = "settings-group-header-collapse-indicator"}(
                    observe(params.isCollapsed),
                    [](bool isCollapsed){
                        if (isCollapsed)
                            return GeneratedSvgs::navigationrightarrow();
                        else
                            return GeneratedSvgs::navigationdownarrow();
                    }
                ),
                span{class_ = "settings-group-header-title"}(std::move(params.headerTitle))
            ),
            div{
                class_ = observe(params.isCollapsed).generate([](bool isCollapsed) {
                    return classes("settings-group-content", isCollapsed ? "collapsed" : "uncollapsed");
                }),
                style = observe(params.isCollapsed).generate([isCollapsed = &params.isCollapsed, currentGroupKey = params.currentGroupKey]() -> std::string {
                    if (currentGroupKey)
                        return "padding-top: 0px;";
                    return fmt::format("padding-top: {};", *isCollapsed ? "0px" : "8px");
                }),
            }(
                groupKeyContainer(),
                std::move(params.content)
            )
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::group(): {}", e.what());
        return div{}("Error loading group: "s + e.what());
    }
}