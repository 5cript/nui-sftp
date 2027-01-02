#pragma once

#include <frontend/events/frontend_events.hpp>
#include <frontend/dialog/multi_input_dialog.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/settings/document_placement_setting.hpp>
#include <frontend/settings/layout_setting.hpp>
#include <frontend/settings/log_options.hpp>
#include <frontend/settings/search/setting_factory.hpp>
#include <shared_data/file_grid_tile_size.hpp>
#include <shared_data/file_grid_view_mode.hpp>
#include <shared_data/theme.hpp>

#include <frontend/settings/atomic_setting/bool_setting.hpp>
#include <frontend/settings/atomic_setting/text_setting.hpp>
#include <frontend/settings/atomic_setting/number_setting.hpp>
#include <frontend/settings/atomic_setting/path_setting.hpp>
#include <frontend/settings/atomic_setting/combo_setting.hpp>
#include <frontend/settings/atomic_setting/map_setting.hpp>
#include <frontend/settings/atomic_setting/list_setting.hpp>
#include <frontend/settings/setting_group.hpp>

#include <persistence/state/state.hpp>

struct GeneralSettings
{
  private:
    /**
     * @brief Creates the identities of the localization settings.
     */
    SettingFactory localizationFactory_;

    /**
     * @brief Creates the identities of the user interface settings.
     */
    SettingFactory userInterfaceFactory_;

    /**
     * @brief Creates the identities of the local filesystem settings.
     */
    SettingFactory localFilesystemFactory_;

    /**
     * @brief Creates the identities of the file tracking settings.
     */
    SettingFactory fileTrackingFactory_;

    /**
     * @brief Creates the identities of the layout settings.
     */
    SettingFactory layoutsFactory_;

    /**
     * @brief Creates the identities of the connection settings.
     */
    SettingFactory connectionsFactory_;

    /**
     * @brief Creates the identities of the editor settings.
     */
    SettingFactory editorFactory_;

  public:
    struct Collapsibles
    {
        Nui::EventContext& eventContext;
        Nui::Observed<bool> localization{eventContext, false};
        Nui::Observed<bool> logging{eventContext, false};
        Nui::Observed<bool> userInterface{eventContext, true};
        Nui::Observed<bool> localFilesystemOptions{eventContext, true};
        Nui::Observed<bool> fileTrackingOptions{eventContext, true};
        Nui::Observed<bool> layouts{eventContext, true};
        Nui::Observed<bool> connections{eventContext, true};
        Nui::Observed<bool> editor{eventContext, true};
    } collapsibleStates{editorFactory_.eventContext()};

    struct Localization
    {
        ComboSetting<std::string, std::string> language;
        /**
         * @brief Persisted as is; not offered in the user interface yet.
         */
        std::string dateTimeFormat{};
    } localization;

    struct UserInterface
    {
        ComboSetting<std::string, std::string> theme;
        ComboSetting<SharedData::DarkLightMode, std::string> darkLightMode;
        ComboSetting<Persistence::ReducedMotion, std::string> reducedMotion;
        BoolSetting<> showHiddenFilesLocally;
        BoolSetting<> showHiddenFilesRemotely;
        BoolSetting<> fileGridPathBarOnTop;
        BoolSetting<> fileGridRemoteOnLeft;
        NumberSetting<int, true> fileGridPageSize;
        ComboSetting<SharedData::FileGridTileSize, std::string> fileGridTileSize;
        ComboSetting<SharedData::FileGridViewMode, std::string> fileGridLeftSideViewMode;
        ComboSetting<SharedData::FileGridViewMode, std::string> fileGridRightSideViewMode;
        MapSetting<> fileGridExtensionIcons;
        ListSetting<false, std::set> neverShowAgainDialogs;
        ListSetting<> localFavorites;
    } userInterface;

    struct LocalFilesystemOptions
    {
        BoolSetting<> preventDeletion;
        BoolSetting<> preventRename;
        BoolSetting<> preventCreateFile;
        BoolSetting<> preventCreateDirectory;
        PathSetting<true> homeOverride;
        PathSetting<true> temporaryDownloadsDirectory;
        ComboSetting<Persistence::RiskyFilePolicy, std::string> openRiskyFiles;
    } localFilesystemOptions;

    struct FileTrackingOptions
    {
        BoolSetting<> autoReupload;
        BoolSetting<> moveRemoteOnLocalMove;
        BoolSetting<> deleteRemoteOnLocalDelete;
        BoolSetting<> checkRemoteChanges;
    } fileTrackingOptions;

    struct Layouts
    {
        LayoutSetting ssh;
        LayoutSetting shell;
        LayoutSetting ftp;
    } layouts;

    struct Connections
    {
        /**
         * @brief Read once at startup, so a change applies after a restart.
         */
        NumberSetting<int, true> ftpEngineThreads;
    } connections;

    struct Editor
    {
        TextSetting<> fontFamily;
        NumberSetting<int, true> fontSize;
        NumberSetting<int, true> tabSize;
        BoolSetting<> insertSpaces;
        BoolSetting<> wordWrap;
        ComboSetting<Persistence::EditorWhitespace, std::string> renderWhitespace;
        NumberSetting<int, true> sizeLimitMebibytes;
        ComboSetting<Persistence::EditorLineEnding, std::string> defaultLineEnding;
        ComboSetting<Persistence::HexBytesPerRow, std::string> hexBytesPerRow;
        DocumentPlacementSetting documentPlacement;
        BoolSetting<> nextToLastDocument;
        BoolSetting<> documentsToFront;
        BoolSetting<> doubleClickOpensText;
    } editor;

    LogOptions logOptions;
    Nui::ListenRemover<decltype(AppWideEvents::availableThemes)> availableThemesListener;
    bool darkLightEventOriginatesHere{false};
    Nui::ListenRemover<decltype(FrontendEvents::darkLightMode)> darkLightModeListener;
    Nui::ListenRemover<decltype(FrontendEvents::fileGridTileSize)> fileGridTileSizeListener;
    Nui::ListenRemover<decltype(FrontendEvents::fileGridLeftSideViewMode)> fileGridLeftSideViewModeListener;
    Nui::ListenRemover<decltype(FrontendEvents::fileGridRightSideViewMode)> fileGridRightSideViewModeListener;

    GeneralSettings(
        SettingFactory const& factory,
        std::function<void()> const& onChange,
        FrontendEvents* events,
        std::function<std::optional<nlohmann::json>(Persistence::TerminalEngineType)> const& obtainCurrentLayout,
        ConfirmDialog& confirmDialog,
        InputDialog& inputDialog,
        MultiInputDialog& multiInputDialog
    );

    void updateThemes(std::vector<std::filesystem::path> paths);

    void applyToState(Persistence::State& state) const;
    void loadFromState(Persistence::State const& state);
    void assumeDefaultsFrom(Persistence::State const& state);
    Nui::ElementRenderer render(
        std::function<void(
            Nui::Observed<std::optional<std::string>>& currentGroupKey,
            Nui::Observed<std::vector<std::string>>& groupKeys
        )> addGroup,
        std::function<void(
            Nui::Observed<std::optional<std::string>>& currentGroupKey,
            Nui::Observed<std::vector<std::string>>& groupKeys
        )> removeGroup,
        std::function<void(
            Nui::Observed<std::optional<std::string>>& currentGroupKey,
            std::optional<std::string> const& newValue,
            Nui::Observed<std::vector<std::string>>& groupKeys,
            SettingGroupParameters::InheritanceBehavior inheritanceBehavior
        )> onChange
    );
};