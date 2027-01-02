#include <frontend/settings/general_settings.hpp>
#include <frontend/settings/addressable_setting.hpp>
#include <frontend/settings/nullopt_reset.hpp>
#include <frontend/settings/setting_notice.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/file_explorer/file_explorer_texts.hpp>

#include <nui-file-explorer/tile_size_name.hpp>

#include <fmt/format.h>

#include <nui/frontend/attributes/draggable.hpp>
#include <nui/frontend/attributes/impl/attribute_factory.hpp>
#include <nui/frontend/attributes/src.hpp>
#include <nui/frontend/elements/img.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::string_literals;

namespace
{
    /** @brief Above this size limit, in MiB, the settings warn that the editor gets slow. */
    constexpr int slowEditorSizeMebibytes = 10;

    struct SelectableLanguage
    {
        std::string_view code;
        /** @brief In the language itself, so that it can be found from any other language. */
        std::string_view name;
        /** @brief File name in the flags directory of the icon assets. */
        std::string_view flag;
        /** @brief Nobody proofread the translation, which the language selection says. */
        bool isAiTranslated = false;
    };

    constexpr std::array<SelectableLanguage, 12> selectableLanguages{{
        {.code = "en_US", .name = "English (US)", .flag = "us.svg"},
        {.code = "de_DE", .name = "Deutsch", .flag = "de.svg"},
        {.code = "fr_FR", .name = "Français", .flag = "fr.svg", .isAiTranslated = true},
        {.code = "es_ES", .name = "Español", .flag = "es.svg", .isAiTranslated = true},
        {.code = "zh_CN", .name = "简体中文", .flag = "cn.svg", .isAiTranslated = true},
        {.code = "ja_JP", .name = "日本語", .flag = "jp.svg", .isAiTranslated = true},
        {.code = "pt_BR", .name = "Português (Brasil)", .flag = "br.svg", .isAiTranslated = true},
        {.code = "ru_RU", .name = "Русский", .flag = "ru.svg", .isAiTranslated = true},
        {.code = "it_IT", .name = "Italiano", .flag = "it.svg", .isAiTranslated = true},
        {.code = "pl_PL", .name = "Polski", .flag = "pl.svg", .isAiTranslated = true},
        {.code = "ko_KR", .name = "한국어", .flag = "kr.svg", .isAiTranslated = true},
        {.code = "uk_UA", .name = "Українська", .flag = "ua.svg", .isAiTranslated = true},
    }};

    std::vector<std::string> selectableLanguageCodes()
    {
        std::vector<std::string> codes;
        codes.reserve(selectableLanguages.size());
        for (auto const& selectable : selectableLanguages)
            codes.emplace_back(selectable.code);
        return codes;
    }

    std::optional<SelectableLanguage> findSelectableLanguage(std::string_view code)
    {
        const auto found = std::ranges::find(selectableLanguages, code, &SelectableLanguage::code);
        if (found == selectableLanguages.end())
            return std::nullopt;
        return *found;
    }

    /** @brief The flag of a language, nothing for a code the settings do not offer. */
    Nui::ElementRenderer languageFlag(std::string const& code)
    {
        using Nui::Elements::img;
        using namespace Nui::Attributes;

        const auto selectable = findSelectableLanguage(code);
        if (!selectable)
            return Nui::nil();

        return img{
            src = fmt::format("nui://app.example/icons/flags/{}", selectable->flag),
            "aria-hidden"_attr = "true",
            draggable = "false",
        }();
    }

    std::string languageName(std::string const& code)
    {
        const auto selectable = findSelectableLanguage(code);
        if (!selectable)
            return code;
        if (selectable->isAiTranslated)
            return fmt::format("{} (AI translated)", selectable->name);
        return std::string{selectable->name};
    }

    /** @brief The disclaimer of an AI translated language, in English and in that language. */
    std::optional<std::string> languageDisclaimer(std::string const& code)
    {
        const auto selectable = findSelectableLanguage(code);
        if (!selectable || !selectable->isAiTranslated)
            return std::nullopt;
        return fmt::format(
            "{}\n\n{}",
            language->getByLang("en_US", "settings", "general", "localization", "aiTranslationDisclaimer"),
            language->getByLang(code, "settings", "general", "localization", "aiTranslationDisclaimer")
        );
    }

    using ViewModeSetting = ComboSetting<SharedData::FileGridViewMode, std::string>;

    /**
     * @brief The global view mode of one file grid side, which every open file grid without a session override
     * follows right away.
     *
     * @param setting The setting being made, read by its change and reset handlers.
     * @param viewMode The view mode of the side shared by every file grid.
     */
    ViewModeSetting viewModeSetting(
        SettingIdentity identity,
        ViewModeSetting& setting,
        Nui::Observed<SharedData::FileGridViewMode>& viewMode,
        std::function<void()> const& onChange
    )
    {
        return ViewModeSetting{
            {
                SharedData::FileGridViewMode::Icons,
                SharedData::FileGridViewMode::Tiles,
                SharedData::FileGridViewMode::Table,
            },
            std::move(identity),
            [&setting, &viewMode, onChange]()
            {
                viewMode = setting.value();
                onChange();
            },
            [&setting, &viewMode, onChange]()
            {
                setting.value(SharedData::defaultFileGridViewMode);
                viewMode = setting.value();
                onChange();
            },
            [](SharedData::FileGridViewMode mode) -> std::string
            {
                return fileGridViewModeName(mode).value_or("???");
            },
        };
    }
}

GeneralSettings::GeneralSettings(
    SettingFactory const& factory,
    std::function<void()> const& onChange,
    FrontendEvents* events,
    std::function<std::optional<nlohmann::json>(Persistence::TerminalEngineType)> const& obtainCurrentLayout,
    ConfirmDialog& confirmDialog,
    InputDialog& inputDialog,
    MultiInputDialog& multiInputDialog
)
    : localizationFactory_{factory.within({"generalSettings"})}
    , userInterfaceFactory_{factory.within({"userInterfaceGroupHeader"})}
    , localFilesystemFactory_{factory.within({"localFilesystemOptionsGroupHeader"})}
    , fileTrackingFactory_{factory.within({"fileTrackingOptionsGroupHeader"})}
    , layoutsFactory_{factory.within({"layoutsGroupHeader"})}
    , connectionsFactory_{factory.within({"connectionsGroupHeader"})}
    , editorFactory_{factory.within({"editorGroupHeader"})}
    , localization{
        .language = {
            selectableLanguageCodes(),
            localizationFactory_.identity({"general", "localization", "language"}),
            [onChange, this, events]()
            {
                onChange();
                events->onLanguageChanged = localization.language.value();
                events->onLanguageChanged.modifyNow();
            },
            [this, events, onChange]()
            {
                localization.language.value(Persistence::State{}.localizationOptions.languageCode);
                events->onLanguageChanged = localization.language.value();
                events->onLanguageChanged.modifyNow();
                onChange();
            },
            languageName,
            languageFlag,
            {},
            languageDisclaimer,
        },
    }
    , userInterface{
        .theme = ComboSetting<std::string, std::string>{
            { std::string{Constants::defaultThemeName} },
            userInterfaceFactory_.identity({"general", "userInterface", "theme"}),
            [this, events, onChange]()
            {
                events->selectedTheme = userInterface.theme.value();
                events->selectedTheme.modifyNow();
                onChange();
            },
            [this, events, onChange]()
            {
                userInterface.theme.value(std::string{Constants::defaultThemeName});
                events->selectedTheme = userInterface.theme.value();
                events->selectedTheme.modifyNow();
                onChange();
            },
            {},
            {},
            [events](){
                events->onReloadThemes = !events->onReloadThemes;
                return true;
            }
        },
        .darkLightMode = ComboSetting<SharedData::DarkLightMode, std::string>{
            { SharedData::DarkLightMode::System, SharedData::DarkLightMode::Dark, SharedData::DarkLightMode::Light },
            userInterfaceFactory_.identity({"general", "userInterface", "darkLightMode"}),
            [this, events, onChange]() {
                Log::info("User changed dark/light mode setting in UI, new value: " + std::to_string(static_cast<int>(userInterface.darkLightMode.value())));
                events->darkLightMode = userInterface.darkLightMode.value();
                events->darkLightMode.eventContext().sync();
            },
            [this, events, onChange]() {
                userInterface.darkLightMode.value(Persistence::UiOptions{}.darkLightMode);
                {
                    darkLightEventOriginatesHere = true;
                    events->darkLightMode = userInterface.darkLightMode.value();
                    events->darkLightMode.eventContext().sync();
                    darkLightEventOriginatesHere = false;
                }
                onChange();
            },
            [](SharedData::DarkLightMode mode) -> std::string
            {
                switch (mode) {
                    case SharedData::DarkLightMode::System:
                        return language->get("settings", "general", "userInterface", "darkLightModeSystem");
                    case SharedData::DarkLightMode::Dark:
                        return language->get("settings", "general", "userInterface", "darkLightModeDark");
                    case SharedData::DarkLightMode::Light:
                        return language->get("settings", "general", "userInterface", "darkLightModeLight");
                }
                return "???";
            },
        },
        .reducedMotion = ComboSetting<Persistence::ReducedMotion, std::string>{
            {Persistence::ReducedMotion::System, Persistence::ReducedMotion::Reduce, Persistence::ReducedMotion::NoPreference},
            userInterfaceFactory_.identity({"general", "userInterface", "reducedMotion"}),
            onChange,
            [this, onChange]()
            {
                userInterface.reducedMotion.value(Persistence::ReducedMotion::System);
                onChange();
            },
            [](Persistence::ReducedMotion preference) -> std::string
            {
                switch (preference)
                {
                    case Persistence::ReducedMotion::System:
                        return language->get("settings", "general", "userInterface", "reducedMotionSystem");
                    case Persistence::ReducedMotion::Reduce:
                        return language->get("settings", "general", "userInterface", "reducedMotionReduce");
                    case Persistence::ReducedMotion::NoPreference:
                        return language->get("settings", "general", "userInterface", "reducedMotionNoPreference");
                }
                return "???";
            },
        },
        .showHiddenFilesLocally = BoolSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "showHiddenFilesLocally"}),
            onChange,
            [this, onChange]()
            {
                userInterface.showHiddenFilesLocally.value(Persistence::UiOptions{}.showHiddenFilesLocally);
                onChange();
            },
        },
        .showHiddenFilesRemotely = BoolSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "showHiddenFilesRemotely"}),
            onChange,
            [this, onChange]()
            {
                userInterface.showHiddenFilesRemotely.value(Persistence::UiOptions{}.showHiddenFilesRemotely);
                onChange();
            },
        },
        .fileGridPathBarOnTop = BoolSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridPathBarOnTop"}),
            onChange,
            [this, onChange]()
            {
                userInterface.fileGridPathBarOnTop.value(
                    Persistence::UiOptions{}.fileGridPathBarOnTop
                );
                onChange();
            },
        },
        .fileGridRemoteOnLeft = BoolSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridRemoteOnLeft"}),
            onChange,
            [this, onChange]()
            {
                userInterface.fileGridRemoteOnLeft.value(Persistence::UiOptions{}.fileGridRemoteOnLeft);
                onChange();
            },
        },
        .fileGridPageSize = NumberSetting<int, true>{
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridPageSize"}),
            onChange,
            [this, onChange]()
            {
                userInterface.fileGridPageSize.value(Persistence::UiOptions{}.fileGridPageSize);
                onChange();
            },
            NumberSetting<int, true>::ConstructionArgs{
                .minValue = 50,
                .maxValue = 10000,
            },
        },
        .fileGridTileSize = ComboSetting<SharedData::FileGridTileSize, std::string>{
            {
                SharedData::FileGridTileSize::Tiny,
                SharedData::FileGridTileSize::Smaller,
                SharedData::FileGridTileSize::Small,
                SharedData::FileGridTileSize::Compact,
                SharedData::FileGridTileSize::Medium,
                SharedData::FileGridTileSize::Large,
                SharedData::FileGridTileSize::Huge,
            },
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridTileSize"}),
            [this, events, onChange]()
            {
                events->fileGridTileSize = userInterface.fileGridTileSize.value();
                onChange();
            },
            [this, events, onChange]()
            {
                userInterface.fileGridTileSize.value(SharedData::defaultFileGridTileSize);
                events->fileGridTileSize = userInterface.fileGridTileSize.value();
                onChange();
            },
            [](SharedData::FileGridTileSize size) -> std::string
            {
                return NuiFileExplorer::describedTileSizeName(fileExplorerViewMenuTexts(), size).value_or("???");
            },
        },
        .fileGridLeftSideViewMode = viewModeSetting(
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridLeftSideViewMode"}),
            userInterface.fileGridLeftSideViewMode,
            events->fileGridLeftSideViewMode,
            onChange
        ),
        .fileGridRightSideViewMode = viewModeSetting(
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridRightSideViewMode"}),
            userInterface.fileGridRightSideViewMode,
            events->fileGridRightSideViewMode,
            onChange
        ),
        .fileGridExtensionIcons = MapSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "fileGridExtensionIcons"}),
            multiInputDialog,
            onChange,
            [this, onChange]()
            {
                userInterface.fileGridExtensionIcons.value(
                    Persistence::UiOptions{}.fileGridExtensionIcons
                );
                onChange();
            }
        },
        .neverShowAgainDialogs = ListSetting<false, std::set>{
            userInterfaceFactory_.identity({"general", "userInterface", "neverShowAgainDialogs"}),
            inputDialog,
            onChange,
            [this, onChange]()
            {
                userInterface.neverShowAgainDialogs.value(
                    Persistence::UiOptions{}.neverShowAgainDialogs
                );
                onChange();
            }
        },
        .localFavorites = ListSetting<>{
            userInterfaceFactory_.identity({"general", "userInterface", "localFavorites"}),
            inputDialog,
            onChange,
            [this, onChange]()
            {
                userInterface.localFavorites.value(Persistence::UiOptions{}.localFavorites);
                onChange();
            }
        },
    }
    , localFilesystemOptions {
        .preventDeletion =
            {
                localFilesystemFactory_.identity({"general", "localFilesystemOptions", "preventDeletion"}),
                onChange,
                [this, onChange]()
                {
                    localFilesystemOptions.preventDeletion.value(Persistence::LocalFilesystemOptions{}.preventDeletion);
                    onChange();
                },
            },
        .preventRename =
            {
                localFilesystemFactory_.identity({"general", "localFilesystemOptions", "preventRename"}),
                onChange,
                [this, onChange]()
                {
                    localFilesystemOptions.preventRename.value(Persistence::LocalFilesystemOptions{}.preventRename);
                    onChange();
                },
            },
        .preventCreateFile =
            {
                localFilesystemFactory_.identity({"general", "localFilesystemOptions", "preventCreateFile"}),
                onChange,
                [this, onChange]()
                {
                    localFilesystemOptions.preventCreateFile.value(Persistence::LocalFilesystemOptions{}.preventCreateFile);
                    onChange();
                },
            },
        .preventCreateDirectory =
            {
                localFilesystemFactory_.identity({"general", "localFilesystemOptions", "preventCreateDirectory"}),
                onChange,
                [this, onChange]()
                {
                    localFilesystemOptions.preventCreateDirectory.value(
                        Persistence::LocalFilesystemOptions{}.preventCreateDirectory
                    );
                    onChange();
                },
            },
        .homeOverride = PathSetting<true>{
            localFilesystemFactory_.identity({"general", "localFilesystemOptions", "homeOverride"}),
            PathSettingType::Directory,
            onChange,
            [this, onChange]()
            {
                localFilesystemOptions.homeOverride.value(Persistence::LocalFilesystemOptions{}.homeOverride);
                onChange();
            },
        },
        .temporaryDownloadsDirectory = PathSetting<true>{
            localFilesystemFactory_.identity({"general", "localFilesystemOptions", "temporaryDownloadsDirectory"}),
            PathSettingType::Directory,
            onChange,
            [this, onChange]()
            {
                localFilesystemOptions.temporaryDownloadsDirectory.value(
                    Persistence::LocalFilesystemOptions{}.temporaryDownloadsDirectory.value_or("%temp%/nui-sftp-downloads")
                );
                onChange();
            },
        },
        .openRiskyFiles = ComboSetting<Persistence::RiskyFilePolicy, std::string>{
            {Persistence::RiskyFilePolicy::Warn, Persistence::RiskyFilePolicy::Never, Persistence::RiskyFilePolicy::Allow},
            localFilesystemFactory_.identity({"general", "localFilesystemOptions", "openRiskyFiles"}),
            onChange,
            [this, onChange]()
            {
                localFilesystemOptions.openRiskyFiles.value(Persistence::RiskyFilePolicy::Warn);
                onChange();
            },
            [](Persistence::RiskyFilePolicy policy) -> std::string
            {
                switch (policy)
                {
                    case Persistence::RiskyFilePolicy::Allow:
                        return language->get("settings", "general", "localFilesystemOptions", "openRiskyFilesAllow");
                    case Persistence::RiskyFilePolicy::Warn:
                        return language->get("settings", "general", "localFilesystemOptions", "openRiskyFilesWarn");
                    case Persistence::RiskyFilePolicy::Never:
                        return language->get("settings", "general", "localFilesystemOptions", "openRiskyFilesNever");
                }
                return "???";
            },
        },
    }
    , fileTrackingOptions{
        .autoReupload = BoolSetting<>{
            fileTrackingFactory_.identity({"general", "fileTrackingOptions", "autoReupload"}),
            onChange,
            [this, onChange]()
            {
                fileTrackingOptions.autoReupload.value(Persistence::FileTrackingOptions{}.autoReupload);
                onChange();
            },
        },
        .moveRemoteOnLocalMove = BoolSetting<>{
            fileTrackingFactory_.identity({"general", "fileTrackingOptions", "moveRemoteOnLocalMove"}),
            onChange,
            [this, onChange]()
            {
                fileTrackingOptions.moveRemoteOnLocalMove.value(Persistence::FileTrackingOptions{}.moveRemoteOnLocalMove);
                onChange();
            },
        },
        .deleteRemoteOnLocalDelete = BoolSetting<>{
            fileTrackingFactory_.identity({"general", "fileTrackingOptions", "deleteRemoteOnLocalDelete"}),
            onChange,
            [this, onChange]()
            {
                fileTrackingOptions.deleteRemoteOnLocalDelete.value(
                    Persistence::FileTrackingOptions{}.deleteRemoteOnLocalDelete
                );
                onChange();
            },
        },
        .checkRemoteChanges = BoolSetting<>{
            fileTrackingFactory_.identity({"general", "fileTrackingOptions", "checkRemoteChanges"}),
            onChange,
            [this, onChange]()
            {
                fileTrackingOptions.checkRemoteChanges.value(true);
                onChange();
            },
        },
    }
    , layouts{
        .ssh = LayoutSetting{
            layoutsFactory_.identity({"general", "layouts", "ssh"}),
            onChange,
            [obtainCurrentLayout]() {
                return obtainCurrentLayout(Persistence::TerminalEngineType::ssh);
            },
            confirmDialog,
            inputDialog,
        },
        .shell = LayoutSetting{
            layoutsFactory_.identity({"general", "layouts", "shell"}),
            onChange,
            [obtainCurrentLayout]() {
                return obtainCurrentLayout(Persistence::TerminalEngineType::shell);
            },
            confirmDialog,
            inputDialog,
        },
        .ftp = LayoutSetting{
            layoutsFactory_.identity({"general", "layouts", "ftp"}),
            onChange,
            [obtainCurrentLayout]() {
                return obtainCurrentLayout(Persistence::TerminalEngineType::ftp);
            },
            confirmDialog,
            inputDialog,
        },
    }
    , connections{
        .ftpEngineThreads = NumberSetting<int, true>{
            connectionsFactory_.identity({"general", "connections", "ftpEngineThreads"}),
            onChange,
            nulloptReset(connections.ftpEngineThreads, onChange),
            NumberSetting<int, true>::ConstructionArgs{
                .minValue = 1,
                .maxValue = Persistence::maximumFtpEngineThreads,
            },
        },
    }
    , editor{
        .fontFamily = TextSetting<>{
            editorFactory_.identity({"general", "editor", "fontFamily"}),
            onChange,
            valueReset(editor.fontFamily, onChange, Persistence::EditorOptions{}.fontFamily),
        },
        .fontSize = NumberSetting<int, true>{
            editorFactory_.identity({"general", "editor", "fontSize"}),
            onChange,
            valueReset(editor.fontSize, onChange, Persistence::EditorOptions{}.fontSize),
            NumberSetting<int, true>::ConstructionArgs{
                .minValue = 6,
                .maxValue = 72,
            },
        },
        .tabSize = NumberSetting<int, true>{
            editorFactory_.identity({"general", "editor", "tabSize"}),
            onChange,
            valueReset(editor.tabSize, onChange, Persistence::EditorOptions{}.tabSize),
            NumberSetting<int, true>::ConstructionArgs{
                .minValue = 1,
                .maxValue = 16,
            },
        },
        .insertSpaces = BoolSetting<>{
            editorFactory_.identity({"general", "editor", "insertSpaces"}),
            onChange,
            valueReset(editor.insertSpaces, onChange, Persistence::EditorOptions{}.insertSpaces),
        },
        .wordWrap = BoolSetting<>{
            editorFactory_.identity({"general", "editor", "wordWrap"}),
            onChange,
            valueReset(editor.wordWrap, onChange, Persistence::EditorOptions{}.wordWrap),
        },
        .renderWhitespace = ComboSetting<Persistence::EditorWhitespace, std::string>{
            {Persistence::EditorWhitespace::None,
                Persistence::EditorWhitespace::Boundary,
                Persistence::EditorWhitespace::Selection,
                Persistence::EditorWhitespace::Trailing,
                Persistence::EditorWhitespace::All},
            editorFactory_.identity({"general", "editor", "renderWhitespace"}),
            onChange,
            valueReset(editor.renderWhitespace, onChange, Persistence::EditorOptions{}.renderWhitespace),
            [](Persistence::EditorWhitespace whitespace) -> std::string
            {
                switch (whitespace)
                {
                    case Persistence::EditorWhitespace::None:
                        return language->get("settings", "general", "editor", "renderWhitespaceNone");
                    case Persistence::EditorWhitespace::Boundary:
                        return language->get("settings", "general", "editor", "renderWhitespaceBoundary");
                    case Persistence::EditorWhitespace::Selection:
                        return language->get("settings", "general", "editor", "renderWhitespaceSelection");
                    case Persistence::EditorWhitespace::Trailing:
                        return language->get("settings", "general", "editor", "renderWhitespaceTrailing");
                    case Persistence::EditorWhitespace::All:
                        return language->get("settings", "general", "editor", "renderWhitespaceAll");
                }
                return "???";
            },
        },
        .sizeLimitMebibytes = NumberSetting<int, true>{
            editorFactory_.identity({"general", "editor", "sizeLimitMebibytes"}),
            onChange,
            valueReset(editor.sizeLimitMebibytes, onChange, Persistence::EditorOptions{}.sizeLimitMebibytes),
            NumberSetting<int, true>::ConstructionArgs{
                .minValue = 1,
                .maxValue = Persistence::maximumEditorSizeLimitMebibytes,
            },
        },
        .defaultLineEnding = ComboSetting<Persistence::EditorLineEnding, std::string>{
            {Persistence::EditorLineEnding::Lf, Persistence::EditorLineEnding::CrLf},
            editorFactory_.identity({"general", "editor", "defaultLineEnding"}),
            onChange,
            valueReset(editor.defaultLineEnding, onChange, Persistence::EditorOptions{}.defaultLineEnding),
            [](Persistence::EditorLineEnding ending) -> std::string
            {
                switch (ending)
                {
                    case Persistence::EditorLineEnding::Lf:
                        return "LF";
                    case Persistence::EditorLineEnding::CrLf:
                        return "CRLF";
                }
                return "???";
            },
        },
        .hexBytesPerRow = ComboSetting<Persistence::HexBytesPerRow, std::string>{
            {Persistence::HexBytesPerRow::Automatic, Persistence::HexBytesPerRow::Eight, Persistence::HexBytesPerRow::Sixteen},
            editorFactory_.identity({"general", "editor", "hexBytesPerRow"}),
            onChange,
            valueReset(editor.hexBytesPerRow, onChange, Persistence::EditorOptions{}.hexBytesPerRow),
            [](Persistence::HexBytesPerRow perRow) -> std::string
            {
                switch (perRow)
                {
                    case Persistence::HexBytesPerRow::Automatic:
                        return language->get("settings", "general", "editor", "hexBytesPerRowAutomatic");
                    case Persistence::HexBytesPerRow::Eight:
                        return "8";
                    case Persistence::HexBytesPerRow::Sixteen:
                        return "16";
                }
                return "???";
            },
        },
        .documentPlacement = DocumentPlacementSetting{
            editorFactory_.identity({"general", "editor", "documentPlacement"}),
            onChange,
            valueReset(editor.documentPlacement, onChange, Persistence::EditorOptions{}.documentPlacement),
        },
        .nextToLastDocument = BoolSetting<>{
            editorFactory_.identity({"general", "editor", "nextToLastDocument"}),
            onChange,
            valueReset(editor.nextToLastDocument, onChange, Persistence::EditorOptions{}.nextToLastDocument),
        },
        .documentsToFront = BoolSetting<>{
            editorFactory_.identity({"general", "editor", "documentsToFront"}),
            onChange,
            valueReset(editor.documentsToFront, onChange, Persistence::EditorOptions{}.documentsToFront),
        },
        .doubleClickOpensText = BoolSetting<>{
            editorFactory_.identity({"general", "editor", "doubleClickOpensText"}),
            onChange,
            valueReset(editor.doubleClickOpensText, onChange, Persistence::EditorOptions{}.doubleClickOpensText),
        },
    }
    , logOptions(factory.within({"loggingAndErrorReportingGroupHeader"}), onChange)
    , availableThemesListener{
        Nui::smartListen(
            events->availableThemes,
            [this](auto const& themes)
            {
                updateThemes(themes);
                updateSettingsPage(userInterfaceFactory_.eventContext());
            }
        )
    }
    , darkLightModeListener{
        Nui::smartListen(
            events->darkLightMode,
            [this](auto value)
            {
                if (darkLightEventOriginatesHere)
                    return;
                this->userInterface.darkLightMode.value(value);
                updateSettingsPage(userInterfaceFactory_.eventContext());
            }
        )
    }
    , fileGridTileSizeListener{
        Nui::smartListen(
            events->fileGridTileSize,
            [this](SharedData::FileGridTileSize value)
            {
                userInterface.fileGridTileSize.value(value);
                updateSettingsPage(userInterfaceFactory_.eventContext());
            }
        )
    }
    , fileGridLeftSideViewModeListener{
        Nui::smartListen(
            events->fileGridLeftSideViewMode,
            [this](SharedData::FileGridViewMode value)
            {
                userInterface.fileGridLeftSideViewMode.value(value);
                updateSettingsPage(userInterfaceFactory_.eventContext());
            }
        )
    }
    , fileGridRightSideViewModeListener{
        Nui::smartListen(
            events->fileGridRightSideViewMode,
            [this](SharedData::FileGridViewMode value)
            {
                userInterface.fileGridRightSideViewMode.value(value);
                updateSettingsPage(userInterfaceFactory_.eventContext());
            }
        )
    }
{
    connections.ftpEngineThreads.fallback(Persistence::ftpEngineThreadsOf(Persistence::State{}));
}

void GeneralSettings::updateThemes(std::vector<std::filesystem::path> paths)
{
    std::vector<std::string> themeNames{{std::string{Constants::defaultThemeName}}};
    for (auto const& themePath : paths)
    {
        const auto name = themePath.filename().stem().string();
        if (name == Constants::defaultThemeName)
            continue;
        themeNames.push_back(name);
    }
    userInterface.theme.options(themeNames);
}

void GeneralSettings::applyToState(Persistence::State& state) const
{
    // Localization Options:
    state.localizationOptions.languageCode = localization.language.value();
    state.localizationOptions.dateTimeFormatString = localization.dateTimeFormat;

    // Ui Options
    state.uiOptions.theme = userInterface.theme.value();
    state.uiOptions.darkLightMode = userInterface.darkLightMode.value();
    state.uiOptions.reducedMotion = userInterface.reducedMotion.value();
    state.uiOptions.showHiddenFilesLocally = userInterface.showHiddenFilesLocally.value();
    state.uiOptions.showHiddenFilesRemotely = userInterface.showHiddenFilesRemotely.value();
    state.uiOptions.fileGridPathBarOnTop = userInterface.fileGridPathBarOnTop.value();
    state.uiOptions.fileGridRemoteOnLeft = userInterface.fileGridRemoteOnLeft.value();
    if (userInterface.fileGridPageSize.valueIsValid())
        state.uiOptions.fileGridPageSize = userInterface.fileGridPageSize.value().value_or(
            Persistence::UiOptions{}.fileGridPageSize
        );
    state.uiOptions.fileGridTileSize = userInterface.fileGridTileSize.value();
    state.uiOptions.fileGridLeftSideViewMode = userInterface.fileGridLeftSideViewMode.value();
    state.uiOptions.fileGridRightSideViewMode = userInterface.fileGridRightSideViewMode.value();
    state.uiOptions.fileGridExtensionIcons = userInterface.fileGridExtensionIcons.value();
    state.uiOptions.neverShowAgainDialogs = userInterface.neverShowAgainDialogs.value();
    state.uiOptions.localFavorites = userInterface.localFavorites.value();

    // File Tracking
    state.fileTrackingOptions.autoReupload = fileTrackingOptions.autoReupload.value();
    state.fileTrackingOptions.moveRemoteOnLocalMove = fileTrackingOptions.moveRemoteOnLocalMove.value();
    state.fileTrackingOptions.deleteRemoteOnLocalDelete = fileTrackingOptions.deleteRemoteOnLocalDelete.value();
    state.fileTrackingOptions.checkRemoteChanges = fileTrackingOptions.checkRemoteChanges.value();

    // Local FS
    state.localFilesystemOptions.preventDeletion = localFilesystemOptions.preventDeletion.value();
    state.localFilesystemOptions.preventRename = localFilesystemOptions.preventRename.value();
    state.localFilesystemOptions.preventCreateFile = localFilesystemOptions.preventCreateFile.value();
    state.localFilesystemOptions.preventCreateDirectory = localFilesystemOptions.preventCreateDirectory.value();
    state.localFilesystemOptions.homeOverride = localFilesystemOptions.homeOverride.value();
    state.localFilesystemOptions.temporaryDownloadsDirectory =
        localFilesystemOptions.temporaryDownloadsDirectory.value();
    state.localFilesystemOptions.openRiskyFiles = localFilesystemOptions.openRiskyFiles.value();

    logOptions.applyToState(state.logOptions);

    if (!state.sessionLayouts)
        state.sessionLayouts.emplace();
    state.sessionLayouts->ssh = layouts.ssh.value();
    state.sessionLayouts->shell = layouts.shell.value();
    state.sessionLayouts->ftp = layouts.ftp.value();

    if (connections.ftpEngineThreads.valueIsValid())
        state.ftpEngineThreads = connections.ftpEngineThreads.value();

    const Persistence::EditorOptions editorDefaults{};
    state.editorOptions.fontFamily = editor.fontFamily.value();
    if (editor.fontSize.valueIsValid())
        state.editorOptions.fontSize = editor.fontSize.value().value_or(editorDefaults.fontSize);
    if (editor.tabSize.valueIsValid())
        state.editorOptions.tabSize = editor.tabSize.value().value_or(editorDefaults.tabSize);
    state.editorOptions.insertSpaces = editor.insertSpaces.value();
    state.editorOptions.wordWrap = editor.wordWrap.value();
    state.editorOptions.renderWhitespace = editor.renderWhitespace.value();
    if (editor.sizeLimitMebibytes.valueIsValid())
        state.editorOptions.sizeLimitMebibytes =
            editor.sizeLimitMebibytes.value().value_or(editorDefaults.sizeLimitMebibytes);
    state.editorOptions.defaultLineEnding = editor.defaultLineEnding.value();
    state.editorOptions.hexBytesPerRow = editor.hexBytesPerRow.value();
    state.editorOptions.documentPlacement = editor.documentPlacement.value();
    state.editorOptions.nextToLastDocument = editor.nextToLastDocument.value();
    state.editorOptions.documentsToFront = editor.documentsToFront.value();
    state.editorOptions.doubleClickOpensText = editor.doubleClickOpensText.value();
}
void GeneralSettings::loadFromState(Persistence::State const& state)
{
    // Localization Options:
    localization.language.value(state.localizationOptions.languageCode);
    localization.dateTimeFormat = state.localizationOptions.dateTimeFormatString;

    // Ui Options
    userInterface.theme.value(state.uiOptions.theme);
    userInterface.darkLightMode.value(state.uiOptions.darkLightMode);
    userInterface.reducedMotion.value(state.uiOptions.reducedMotion.value_or(Persistence::ReducedMotion::System));
    userInterface.showHiddenFilesLocally.value(state.uiOptions.showHiddenFilesLocally);
    userInterface.showHiddenFilesRemotely.value(state.uiOptions.showHiddenFilesRemotely);
    userInterface.fileGridPathBarOnTop.value(state.uiOptions.fileGridPathBarOnTop);
    userInterface.fileGridRemoteOnLeft.value(state.uiOptions.fileGridRemoteOnLeft);
    userInterface.fileGridPageSize.value(state.uiOptions.fileGridPageSize);
    userInterface.fileGridTileSize.value(
        state.uiOptions.fileGridTileSize.value_or(SharedData::defaultFileGridTileSize)
    );
    userInterface.fileGridLeftSideViewMode.value(
        state.uiOptions.fileGridLeftSideViewMode.value_or(SharedData::defaultFileGridViewMode)
    );
    userInterface.fileGridRightSideViewMode.value(
        state.uiOptions.fileGridRightSideViewMode.value_or(SharedData::defaultFileGridViewMode)
    );
    userInterface.fileGridExtensionIcons.value(state.uiOptions.fileGridExtensionIcons);
    userInterface.neverShowAgainDialogs.value(state.uiOptions.neverShowAgainDialogs);
    userInterface.localFavorites.value(state.uiOptions.localFavorites);

    // File Tracking
    fileTrackingOptions.autoReupload.value(state.fileTrackingOptions.autoReupload);
    fileTrackingOptions.moveRemoteOnLocalMove.value(state.fileTrackingOptions.moveRemoteOnLocalMove);
    fileTrackingOptions.deleteRemoteOnLocalDelete.value(state.fileTrackingOptions.deleteRemoteOnLocalDelete);
    fileTrackingOptions.checkRemoteChanges.value(state.fileTrackingOptions.checkRemoteChanges.value_or(true));

    // Local FS
    localFilesystemOptions.preventDeletion.value(state.localFilesystemOptions.preventDeletion);
    localFilesystemOptions.preventRename.value(state.localFilesystemOptions.preventRename);
    localFilesystemOptions.preventCreateFile.value(state.localFilesystemOptions.preventCreateFile);
    localFilesystemOptions.preventCreateDirectory.value(state.localFilesystemOptions.preventCreateDirectory);
    localFilesystemOptions.homeOverride.value(state.localFilesystemOptions.homeOverride);
    localFilesystemOptions.openRiskyFiles.value(
        state.localFilesystemOptions.openRiskyFiles.value_or(Persistence::RiskyFilePolicy::Warn)
    );
    localFilesystemOptions.temporaryDownloadsDirectory.value(
        state.localFilesystemOptions.temporaryDownloadsDirectory.value_or("%temp%/nui-sftp-downloads")
    );

    logOptions.loadFromState(state.logOptions);

    const auto sessionLayouts = state.sessionLayouts.value_or(Persistence::SessionLayouts{});
    layouts.ssh.value(sessionLayouts.ssh);
    layouts.shell.value(sessionLayouts.shell);
    layouts.ftp.value(sessionLayouts.ftp);

    connections.ftpEngineThreads.value(state.ftpEngineThreads);

    editor.fontFamily.value(state.editorOptions.fontFamily);
    editor.fontSize.value(state.editorOptions.fontSize);
    editor.tabSize.value(state.editorOptions.tabSize);
    editor.insertSpaces.value(state.editorOptions.insertSpaces);
    editor.wordWrap.value(state.editorOptions.wordWrap);
    editor.renderWhitespace.value(state.editorOptions.renderWhitespace);
    // A limit saved by a build that allowed more shows as the one that applies.
    editor.sizeLimitMebibytes.value(
        std::clamp(state.editorOptions.sizeLimitMebibytes, 1, Persistence::maximumEditorSizeLimitMebibytes)
    );
    editor.defaultLineEnding.value(state.editorOptions.defaultLineEnding);
    editor.hexBytesPerRow.value(state.editorOptions.hexBytesPerRow);
    editor.documentPlacement.value(state.editorOptions.documentPlacement);
    editor.nextToLastDocument.value(state.editorOptions.nextToLastDocument);
    editor.documentsToFront.value(state.editorOptions.documentsToFront);
    editor.doubleClickOpensText.value(state.editorOptions.doubleClickOpensText);
}
void GeneralSettings::assumeDefaultsFrom(Persistence::State const&)
{
    // Nothing here.
}
Nui::ElementRenderer GeneralSettings::render(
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
)
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        // clang-format off
        auto localizationUi = fragment(
            localization.language()
        );

        auto userInterfaceUi = fragment(
            userInterface.theme(),
            userInterface.darkLightMode(),
            userInterface.reducedMotion(),
            userInterface.showHiddenFilesLocally(),
            userInterface.showHiddenFilesRemotely(),
            userInterface.fileGridPathBarOnTop(),
            userInterface.fileGridRemoteOnLeft(),
            userInterface.fileGridPageSize(),
            userInterface.fileGridTileSize(),
            userInterface.fileGridLeftSideViewMode(),
            userInterface.fileGridRightSideViewMode(),
            userInterface.fileGridExtensionIcons(),
            userInterface.neverShowAgainDialogs(),
            userInterface.localFavorites()
        );

        auto localFilesystemOptionsUi = fragment(
            localFilesystemOptions.preventDeletion(),
            localFilesystemOptions.preventRename(),
            localFilesystemOptions.preventCreateFile(),
            localFilesystemOptions.preventCreateDirectory(),
            localFilesystemOptions.homeOverride(),
            localFilesystemOptions.temporaryDownloadsDirectory(),
            localFilesystemOptions.openRiskyFiles()
        );

        auto fileTrackingOptionsUi = fragment(
            fileTrackingOptions.autoReupload(),
            fileTrackingOptions.moveRemoteOnLocalMove(),
            fileTrackingOptions.deleteRemoteOnLocalDelete(),
            fileTrackingOptions.checkRemoteChanges()
        );

        auto editorUi = fragment(
            editor.fontFamily(),
            editor.fontSize(),
            editor.tabSize(),
            editor.insertSpaces(),
            editor.wordWrap(),
            editor.renderWhitespace(),
            editor.sizeLimitMebibytes(),
            settingNotice(editor.sizeLimitMebibytes.state(), {
                {
                    .above = slowEditorSizeMebibytes,
                    .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                    .text = []() { return language->getObserved("settings", "general", "editor", "sizeLimitSlowWarning"); },
                },
            }),
            editor.defaultLineEnding(),
            editor.hexBytesPerRow(),
            editor.documentPlacement(),
            editor.nextToLastDocument(),
            editor.documentsToFront(),
            editor.doubleClickOpensText()
        );

        auto layoutsUi = fragment(
            layouts.ssh(),
            layouts.shell(),
            layouts.ftp()
        );
        // clang-format on

        // clang-format off
        return fragment(
            group({
                .isCollapsed = collapsibleStates.localization,
                .content = std::move(localizationUi),
                .headerTitle = language->getObserved("settings", "generalSettings"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.logging,
                .content = logOptions.render(),
                .headerTitle = language->getObserved("settings", "loggingAndErrorReportingGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.userInterface,
                .content = std::move(userInterfaceUi),
                .headerTitle = language->getObserved("settings", "userInterfaceGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.localFilesystemOptions,
                .content = std::move(localFilesystemOptionsUi),
                .headerTitle = language->getObserved("settings", "localFilesystemOptionsGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.fileTrackingOptions,
                .content = std::move(fileTrackingOptionsUi),
                .headerTitle = language->getObserved("settings", "fileTrackingOptionsGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.editor,
                .content = std::move(editorUi),
                .headerTitle = language->getObserved("settings", "editorGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.connections,
                .content = connections.ftpEngineThreads(),
                .headerTitle = language->getObserved("settings", "connectionsGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            }),
            group({
                .isCollapsed = collapsibleStates.layouts,
                .content = std::move(layoutsUi),
                .headerTitle = language->getObserved("settings", "layoutsGroupHeader"),
                .addGroup = addGroup,
                .removeGroup = removeGroup,
                .onChangeGroup = onChange,
            })
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::generalSettings(): {}", e.what());
        return div{}("Error loading general settings section: "s + e.what());
    }
}