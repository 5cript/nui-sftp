#pragma once

#include <nui-file-explorer/places_provider_interface.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief The default places of a server, derived from the home directory there.
 */
struct RemotePlaces
{
    /** @brief Empty until the server told it. */
    std::filesystem::path home{};
    /** @brief Whether the places come from the user-dirs.dirs file of the server when it has one. */
    bool readUserDirectories{true};
    /** @brief Kind and path of the places besides home, determined once per home. */
    std::optional<std::vector<std::pair<std::string, std::filesystem::path>>> known{};

    /**
     * @brief The entries of the places panel, none without a home.
     */
    std::vector<NuiFileExplorer::IPlacesProvider::PlaceEntry> entries() const;
};
