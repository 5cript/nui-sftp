#pragma once

#include <frontend/file_explorer/remote_places.hpp>

#include <nui-file-explorer/item.hpp>

#include <filesystem>
#include <optional>
#include <vector>

/**
 * @brief What the model of a file explorer side shows, for the model that replaces it.
 */
struct SideModelSnapshot
{
    /** @brief The directory to open, empty when the side was not at any yet. */
    std::filesystem::path directory{};
    /** @brief The directory of @ref items, another one while a listing was loading. */
    std::filesystem::path listedDirectory{};
    std::vector<NuiFileExplorer::Item> items{};
    std::filesystem::path previousDirectory{};
    std::vector<std::filesystem::path> favorites{};
    /** @brief Nothing for a local side. */
    std::optional<RemotePlaces> places{};
};
