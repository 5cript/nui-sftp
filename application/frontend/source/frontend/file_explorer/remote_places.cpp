#include <frontend/file_explorer/remote_places.hpp>
#include <frontend/file_explorer/place_names.hpp>

#include <algorithm>
#include <iterator>

std::vector<NuiFileExplorer::IPlacesProvider::PlaceEntry> RemotePlaces::entries() const
{
    using NuiFileExplorer::IPlacesProvider;

    if (home.empty())
        return {};
    std::vector<IPlacesProvider::PlaceEntry> entries{
        {.icon = iconForPlaceKind("home"), .name = placeDisplayName("home", "home"), .path = home.generic_string()}
    };
    if (!known)
        return entries;

    std::ranges::transform(
        *known,
        std::back_inserter(entries),
        [](std::pair<std::string, std::filesystem::path> const& place)
        {
            return IPlacesProvider::PlaceEntry{
                .icon = iconForPlaceKind(place.first),
                .name = placeDisplayName(place.first, place.first),
                .path = place.second.generic_string(),
            };
        }
    );
    return entries;
}
