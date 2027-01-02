#pragma once

#include <frontend/file_explorer/side_origin.hpp>

#include <nui-file-explorer/texts.hpp>
#include <nui-file-explorer/error.hpp>
#include <shared_data/file_grid_view_mode.hpp>

#include <optional>
#include <string>

/**
 * @brief The texts of the file explorer in the current language.
 */
NuiFileExplorer::Texts fileExplorerTexts();

/**
 * @brief The texts of the View menu in the current language, which also name the tile sizes.
 */
NuiFileExplorer::Texts::ViewMenu fileExplorerViewMenuTexts();

/**
 * @brief The name of @p mode in the current language, as the View menu shows it. Nothing for a value outside the enum.
 */
std::optional<std::string> fileGridViewModeName(SharedData::FileGridViewMode mode);

/**
 * @brief The word the file explorer shows for @p origin, in the current language.
 */
std::string sideOriginLabel(SideOrigin origin);

/**
 * @brief The message for an error the file explorer reports, in the current language.
 */
std::string fileExplorerErrorText(NuiFileExplorer::Error const& error);
