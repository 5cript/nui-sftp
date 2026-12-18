#pragma once

#include <frontend/settings/atomic_setting/setting.hpp>
#include <persistence/state/editor_options.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <array>
#include <cstddef>
#include <functional>

/**
 * @brief Where new document tabs open, picked on a miniature of the default dock layout. Each tab area of it offers
 *        the drop zones of a tab drag: its middle places documents as tabs of the area, an edge splits it. A sentence
 *        repeats the choice in words.
 */
class DocumentPlacementSetting : public Setting<false, Persistence::DocumentPlacement>
{
  public:
    using SettingBase = Setting<false, Persistence::DocumentPlacement>;
    using SettingBase::value;

    /** @brief The tab areas of the miniature: the terminal, the operation queue and the file explorer. */
    static constexpr std::size_t areaCount = 3u;

    DocumentPlacementSetting(
        SettingIdentity identity,
        std::function<void()> onChange,
        std::function<void()> resetAction
    );

    Nui::ElementRenderer renderRow(LanguageObservedText labelText) override;

    /**
     * @brief Takes @p placement and aims the miniature's tab area of its anchor at it.
     */
    void value(Persistence::DocumentPlacement const& placement) override;

  private:
    void choose(Persistence::DocumentPlacement const& placement);
    /** @brief The anchor the tab area @p area of the miniature aims its drop zones at. */
    Persistence::DocumentAnchor aimedAnchor(std::size_t area) const;
    Nui::ElementRenderer renderArea(std::size_t area);
    Nui::ElementRenderer renderZone(std::size_t area, Persistence::DocumentPlacementAction action);

  private:
    /** @brief Per tab area of the miniature, the index of the tab its drop zones aim at. */
    Nui::Observed<std::array<std::size_t, areaCount>> aimed_;
};
