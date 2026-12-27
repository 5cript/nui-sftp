#pragma once

#include <nui-file-explorer/side_id.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NuiFileExplorer
{
    namespace Detail
    {
        constexpr std::string_view sideDragTypePrefix = "application/x-nui-file-explorer-side-";
    }

    /**
     * @brief The drag data type that marks a drag of items from the side @p id. Unlike the data, the types can be
     *        read while the drag is still over a side. Browsers turn types into lower case, which the ids already are.
     */
    inline std::string sideDragTypeOf(SideId const& id)
    {
        return fmt::format("{}{}", Detail::sideDragTypePrefix, id.value());
    }

    /**
     * @brief The side a drag with the data types @p types comes from, nothing for a drag from elsewhere.
     */
    inline std::optional<SideId> sideOfDragTypes(std::vector<std::string> const& types)
    {
        for (auto const& type : types)
        {
            if (type.starts_with(Detail::sideDragTypePrefix))
                return SideId{type.substr(Detail::sideDragTypePrefix.size())};
        }
        return std::nullopt;
    }

    /**
     * @brief Whether a drag from elsewhere with the data types @p types brings files, as far as the types tell. A
     *        dragged text may still turn out to be a path.
     */
    inline bool bringsFiles(std::vector<std::string> const& types)
    {
        return std::ranges::any_of(
            types,
            [](std::string const& type)
            {
                return type == "Files" || type == "text/uri-list";
            }
        );
    }
}
