#pragma once

#include <persistence/state_core.hpp>
#include <shared_data/file_grid_tile_size.hpp>
#include <shared_data/file_grid_view_mode.hpp>
#include <shared_data/theme.hpp>
#include <constants/persistence.hpp>

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace Persistence
{
    /**
     * @brief What the page's prefers-reduced-motion media feature reports.
     */
    enum class ReducedMotion
    {
        System,
        Reduce,
        NoPreference
    };
    BOOST_DESCRIBE_ENUM(ReducedMotion, System, Reduce, NoPreference)

    struct UiOptions : public DefaultMissingMember
    {
        std::string theme{Constants::defaultThemeName};
        SharedData::DarkLightMode darkLightMode{SharedData::DarkLightMode::System};
        std::optional<ReducedMotion> reducedMotion{std::nullopt};
        bool showHiddenFilesLocally{false};
        bool showHiddenFilesRemotely{false};
        bool fileGridPathBarOnTop{false};
        // The file explorer shows the remote side in the left column, chosen in the origin menu of a side.
        bool fileGridRemoteOnLeft{false};

        /** @brief Missing in the configs of versions before the origin menu, see DefaultMissingMember. */
        static constexpr std::array<std::string_view, 1u> silentlyDefaulted{"fileGridRemoteOnLeft"};

        // Items per page in the file grid pagination footer. The user prefers unpaginated UX,
        // so the default is intentionally large; the footer hides itself when the directory
        // (or filtered match set) fits within one page.
        int fileGridPageSize{500};
        /**
         * @brief Size of the tiles in the icon view of every file grid. Optional so that profiles of earlier
         * versions load without a missing field warning; nothing means the default size.
         */
        std::optional<SharedData::FileGridTileSize> fileGridTileSize{std::nullopt};
        /**
         * @brief View mode of the left side of every file grid. Optional so that
         * profiles of earlier versions load without a missing field warning; nothing means the default view mode.
         */
        std::optional<SharedData::FileGridViewMode> fileGridLeftSideViewMode{std::nullopt};
        /**
         * @brief View mode of the right side of every file grid, see fileGridLeftSideViewMode.
         */
        std::optional<SharedData::FileGridViewMode> fileGridRightSideViewMode{std::nullopt};
        /**
         * @brief View mode of the second local side. Nothing until the user picks one, the side then
         * starts like the first one.
         */
        std::optional<SharedData::FileGridViewMode> fileGridSecondLocalSideViewMode{std::nullopt};
        /**
         * @brief Whether the second local side shows hidden files, see fileGridSecondLocalSideViewMode.
         */
        std::optional<bool> showHiddenFilesOnSecondLocalSide{std::nullopt};
        /**
         * @brief View mode of the second remote side, see fileGridSecondLocalSideViewMode.
         */
        std::optional<SharedData::FileGridViewMode> fileGridSecondRemoteSideViewMode{std::nullopt};
        /**
         * @brief Whether the second remote side shows hidden files, see fileGridSecondLocalSideViewMode.
         */
        std::optional<bool> showHiddenFilesOnSecondRemoteSide{std::nullopt};
        std::set<std::string> neverShowAgainDialogs{};
        std::vector<std::string> localFavorites{};
        // Whether the first-launch onboarding flow has been completed
        // (finished or dismissed). Set once; never auto-reset.
        bool onboardingCompleted{false};
        std::map<std::string /*extension*/, std::string /*assetPath*/> fileGridExtensionIcons{
            {".cpp", "icons/file-types/cplusplus.svg"},
            {".hpp", "icons/file-types/cplusplus.svg"},
            {".cxx", "icons/file-types/cplusplus.svg"},
            {".hxx", "icons/file-types/cplusplus.svg"},
            {".tpp", "icons/file-types/cplusplus.svg"},
            {".c", "icons/file-types/c.svg"},
            {".h", "icons/file-types/c.svg"},
            {".cc", "icons/file-types/cplusplus.svg"},
            {".hh", "icons/file-types/cplusplus.svg"},
            {".js", "icons/file-types/javascript.svg"},
            {".html", "icons/file-types/html5.svg"},
            {".css", "icons/file-types/css.svg"},
            {".java", "icons/file-types/openjdk.svg"},
            {".jar", "icons/file-types/openjdk.svg"},
            {".cs", "icons/file-types/file-code.svg"},
            {".log", "icons/file.svg"},
            {".sqlite", "icons/file-types/sqlite.svg"},
            {".rs", "icons/file-types/rust.svg"},
            {".swift", "icons/file-types/swift.svg"},
            {".py", "icons/file-types/python.svg"},
        };
    };
    BOOST_DESCRIBE_STRUCT(
        UiOptions,
        (),
        (theme,
            darkLightMode,
            reducedMotion,
            showHiddenFilesLocally,
            showHiddenFilesRemotely,
            fileGridPathBarOnTop,
            fileGridRemoteOnLeft,
            fileGridPageSize,
            fileGridTileSize,
            fileGridLeftSideViewMode,
            fileGridRightSideViewMode,
            fileGridSecondLocalSideViewMode,
            showHiddenFilesOnSecondLocalSide,
            fileGridSecondRemoteSideViewMode,
            showHiddenFilesOnSecondRemoteSide,
            neverShowAgainDialogs,
            localFavorites,
            onboardingCompleted,
            fileGridExtensionIcons)
    )

    /**
     * @brief Rewrites file type icon paths of earlier versions to the icons shipped now.
     * @param uiOptions Options whose fileGridExtensionIcons are updated in place.
     * @return Whether any path was rewritten.
     */
    bool updateOutdatedExtensionIconPaths(UiOptions& uiOptions);
}