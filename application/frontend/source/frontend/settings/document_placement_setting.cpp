#include <frontend/settings/document_placement_setting.hpp>
#include <frontend/test_injections.hpp>
#include <utility/language.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <boost/describe/enum_to_string.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using Persistence::DocumentAnchor;
    using Persistence::DocumentPlacementAction;

    /**
     * @brief The anchors of the miniature's tab areas, those of the default layout: the terminal, the operation queue
     *        with File Tracking below it, and the file explorer with the command panels on the right.
     */
    std::vector<DocumentAnchor> anchorsOfArea(std::size_t area)
    {
        switch (area)
        {
            case 0u:
                return {DocumentAnchor::Terminal};
            case 1u:
                return {DocumentAnchor::OperationQueue, DocumentAnchor::FileTracking};
            default:
                return {DocumentAnchor::FileExplorer, DocumentAnchor::CommandHistory, DocumentAnchor::CommandSnippets};
        }
    }

    std::string nameOf(DocumentAnchor anchor)
    {
        return boost::describe::enum_to_string(anchor, "");
    }

    std::string nameOf(DocumentPlacementAction action)
    {
        return boost::describe::enum_to_string(action, "");
    }

    std::string tabTitleOf(DocumentAnchor anchor)
    {
        switch (anchor)
        {
            case DocumentAnchor::FileExplorer:
                return language->get("sessionFrontend", "fileExplorer");
            case DocumentAnchor::Terminal:
                return language->get("sessionFrontend", "terminal");
            case DocumentAnchor::OperationQueue:
                return language->get("sessionFrontend", "operationQueue");
            case DocumentAnchor::FileTracking:
                return language->get("sessionFrontend", "fileTracking");
            case DocumentAnchor::CommandHistory:
                return language->get("sessionFrontend", "commandHistory");
            case DocumentAnchor::CommandSnippets:
                return language->get("sessionFrontend", "commandSnippets");
        }
        return {};
    }

    /**
     * @brief The placement in words, as "In a split right of the File Explorer".
     */
    std::string sentenceOf(Persistence::DocumentPlacement const& placement)
    {
        const auto actionKey = fmt::format("documentAction{}", nameOf(placement.action));
        const auto anchorKey = fmt::format("documentAnchor{}", nameOf(placement.anchor));
        return fmt::format(
            fmt::runtime(language->get("settings", "general", "editor", actionKey.c_str())),
            language->get("settings", "general", "editor", anchorKey.c_str())
        );
    }

    /**
     * @brief The miniature's tab area that holds @p anchor and the anchor's index in it.
     */
    std::optional<std::pair<std::size_t, std::size_t>> positionOf(DocumentAnchor anchor)
    {
        for (std::size_t area = 0u; area < DocumentPlacementSetting::areaCount; ++area)
        {
            const auto anchors = anchorsOfArea(area);
            const auto found = std::ranges::find(anchors, anchor);
            if (found != anchors.end())
                return std::pair{area, static_cast<std::size_t>(found - anchors.begin())};
        }
        return std::nullopt;
    }

    Nui::ElementRenderer passThrough(long long, Nui::ElementRenderer const& renderer)
    {
        return renderer;
    }
}

DocumentPlacementSetting::DocumentPlacementSetting(
    SettingIdentity identity,
    std::function<void()> onChange,
    std::function<void()> resetAction
)
    : SettingBase{std::move(identity), std::move(onChange), std::move(resetAction)}
    , aimed_{identity_.eventContext(), std::array<std::size_t, areaCount>{}}
{}

void DocumentPlacementSetting::value(Persistence::DocumentPlacement const& placement)
{
    if (const auto position = positionOf(placement.anchor); position)
    {
        aimed_.value()[position->first] = position->second;
        aimed_.modify();
    }
    SettingBase::value(placement);
}

void DocumentPlacementSetting::choose(Persistence::DocumentPlacement const& placement)
{
    value(placement);
    onChange_();
}

DocumentAnchor DocumentPlacementSetting::aimedAnchor(std::size_t area) const
{
    const auto anchors = anchorsOfArea(area);
    return anchors[std::min(aimed_.value()[area], anchors.size() - 1u)];
}

Nui::ElementRenderer DocumentPlacementSetting::renderZone(std::size_t area, DocumentPlacementAction action)
{
    using namespace Nui::Attributes;
    using Nui::Elements::button;

    const auto sentence = [this, area, action]()
    {
        return sentenceOf({.anchor = aimedAnchor(area), .action = action});
    };
    // clang-format off
    return button{
        class_ = Nui::observe(state_, aimed_).generate([this, area, action]() {
            const bool chosen = state_.value().anchor == aimedAnchor(area) && state_.value().action == action;
            return fmt::format("document-placement-zone {}{}", nameOf(action), chosen ? " chosen" : "");
        }),
        title = Nui::observe(aimed_).generate(sentence),
        "aria-label"_attr = Nui::observe(aimed_).generate(sentence),
        TEST_ATTRIBUTE("action", nameOf(action))
        onClick = [this, area, action]()
        {
            choose({.anchor = aimedAnchor(area), .action = action});
        },
    }();
    // clang-format on
}

Nui::ElementRenderer DocumentPlacementSetting::renderArea(std::size_t area)
{
    using namespace Nui::Attributes;
    using namespace Nui::Elements;
    using Nui::Elements::div;
    using Nui::Elements::span;

    const auto anchors = anchorsOfArea(area);
    std::vector<Nui::ElementRenderer> tabs{};
    for (std::size_t index = 0u; index < anchors.size(); ++index)
    {
        const auto anchor = anchors[index];
        // clang-format off
        tabs.push_back(
            button{
                class_ = Nui::observe(aimed_).generate([this, area, anchor]() {
                    return aimedAnchor(area) == anchor ? "document-placement-tab current" : "document-placement-tab";
                }),
                TEST_ATTRIBUTE("tab", nameOf(anchor))
                onClick = [this, area, index]()
                {
                    aimed_.value()[area] = index;
                    aimed_.modify();
                },
            }(tabTitleOf(anchor))
        );
        // clang-format on
    }

    // clang-format off
    return div{
        class_ = Nui::observe(state_, aimed_).generate([this, area]() {
            return state_.value().anchor == aimedAnchor(area) ? "document-placement-area anchor" : "document-placement-area";
        }),
        TEST_ATTRIBUTE("anchor", Nui::observe(aimed_).generate([this, area]() { return nameOf(aimedAnchor(area)); }))
    }(
        div{class_ = "document-placement-tabs"}(Nui::range(std::move(tabs)), passThrough),
        div{class_ = "document-placement-body"}(Nui::observe(aimed_).generate([this, area]() {
            return tabTitleOf(aimedAnchor(area));
        })),
        div{class_ = "document-placement-zones"}(
            renderZone(area, DocumentPlacementAction::SplitAbove),
            renderZone(area, DocumentPlacementAction::SplitBelow),
            renderZone(area, DocumentPlacementAction::SplitLeft),
            renderZone(area, DocumentPlacementAction::SplitRight),
            renderZone(area, DocumentPlacementAction::Tab)
        )
    );
    // clang-format on
}

Nui::ElementRenderer DocumentPlacementSetting::renderRow(LanguageObservedText labelText)
{
    using namespace Nui::Attributes;
    using namespace Nui::Elements;
    using Nui::Elements::div;
    using Nui::Elements::span;

    // clang-format off
    return div{}(
        SettingBase::label(std::move(labelText)),
        span{
            class_ = "document-placement-sentence",
            TEST_ID("document-placement-sentence")
        }(
            observe(state_),
            [this]()
            {
                return sentenceOf(state_.value());
            }
        ),
        reset(),
        help(),
        div{
            class_ = "document-placement-picker",
            TEST_ID("document-placement")
        }(
            div{class_ = "document-placement-dock"}(
                div{class_ = "document-placement-column"}(renderArea(0u), renderArea(1u)),
                renderArea(2u)
            ),
            span{class_ = "document-placement-hint"}(
                language->get("settings", "general", "editor", "documentPlacementHint")
            )
        )
    );
    // clang-format on
}
