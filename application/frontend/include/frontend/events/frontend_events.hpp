#pragma once

#include <events/app_event_context.hpp>
#include <events/app_wide_events.hpp>
#include <shared_data/file_grid_tile_size.hpp>
#include <shared_data/file_grid_view_mode.hpp>
#include <shared_data/theme.hpp>
#include <constants/persistence.hpp>

#include <persistence/state/state.hpp>

#include <cstddef>
#include <string>

/**
 * @brief Version of the running program, as reported by the backend.
 */
struct AppVersion
{
    std::string version{};
    std::string gitTag{};
    std::string gitBranch{};
    /// Name and version of the browser engine, for example "Chromium 154.0.8037.98 (CEF 154.0.34)".
    std::string browserEngine{};
};

/**
 * @brief A request to open a session of the settings.
 */
struct NewSessionRequest
{
    std::string name{};
    /**
     * @brief The index of the user to log in as, 0 for the default user of the server.
     */
    std::size_t userIndex{0u};
};

struct FrontendEvents : public AppWideEvents
{
    FrontendEvents()
        : AppWideEvents()
    {}

    Nui::Observed<NewSessionRequest> onNewSession{};
    /// Fires (via `.modify()`) when the user clicks the "Add New" entry in
    /// the Settings side panel. Carries no payload — the new-session dialog
    /// owns the actual creation flow; this is purely an intent signal for
    /// observers like the onboarding orchestrator.
    Nui::Observed<bool> onAddNewSessionRequested{false};
    Nui::Observed<bool> settingsOpen{false};
    /// Latches to true the first time the Settings panel finishes its
    /// initial 3-pass reveal (loader -> heavy subtree mount -> loader hidden).
    /// Stays true for the rest of the session; consumers that need to wait
    /// for the panel to be visually settled (e.g. onboarding step 2) can
    /// gate on this rather than polling the DOM.
    Nui::Observed<bool> settingsInitialLoadComplete{false};
    Nui::Observed<bool> licensesOpen{false};
    /**
     * @brief Filled once from the backend after setup, empty until then.
     */
    Nui::Observed<AppVersion> appVersion{};
    /// Whether the notification log page is shown; opened from the toolbar or by clicking a toast.
    Nui::Observed<bool> notificationLogOpen{false};
    /// Opens settings and scrolls to the rendered element whose DOM id equals
    /// this string. Settings walks up from the element to find its
    /// [data-settings-section] ancestor and activates that section first, so
    /// the target is actually visible before the scroll.
    /// Consumers should use `requestOpenSettingsAtId()` rather than setting
    /// this directly.
    Nui::Observed<std::optional<std::string>> requestedSettingScrollId{};
    Nui::Observed<Persistence::State> onSettingsChanged{};
    Nui::Observed<std::string> selectedTheme{std::string{Constants::defaultThemeName}};
    Nui::Observed<SharedData::DarkLightMode> darkLightMode{SharedData::DarkLightMode::System};
    /**
     * @brief Tile size of the icon view, shared by every file grid. Whoever changes it also saves it.
     */
    Nui::Observed<SharedData::FileGridTileSize> fileGridTileSize{SharedData::defaultFileGridTileSize};
    /**
     * @brief View mode of the left side of every file grid. Whoever changes it also saves it.
     */
    Nui::Observed<SharedData::FileGridViewMode> fileGridLeftSideViewMode{SharedData::defaultFileGridViewMode};
    /**
     * @brief View mode of the right side of every file grid, see fileGridLeftSideViewMode.
     */
    Nui::Observed<SharedData::FileGridViewMode> fileGridRightSideViewMode{SharedData::defaultFileGridViewMode};
    /**
     * @brief View mode the user picked for the second local side since the start, nothing before. Whoever changes it
     * also saves it.
     */
    Nui::Observed<std::optional<SharedData::FileGridViewMode>> fileGridSecondLocalSideViewMode{};
    /**
     * @brief The same for the second remote side, see fileGridSecondLocalSideViewMode.
     */
    Nui::Observed<std::optional<SharedData::FileGridViewMode>> fileGridSecondRemoteSideViewMode{};

    /// Open the settings dialog and scroll it to the element with the given
    /// DOM id. The id must be present on something inside a rendered settings
    /// section (see `addressableSetting()`).
    void requestOpenSettingsAtId(std::string htmlId)
    {
        settingsOpen = true;
        requestedSettingScrollId = std::move(htmlId);
    }
};