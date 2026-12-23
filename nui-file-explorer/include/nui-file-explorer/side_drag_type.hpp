#pragma once

#include <ids/ids.hpp>

#include <fmt/format.h>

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
    inline std::string sideDragTypeOf(Ids::SideId const& id)
    {
        return fmt::format("{}{}", Detail::sideDragTypePrefix, id.value());
    }

    /**
     * @brief The side a drag with the data types @p types comes from, nothing for a drag from elsewhere.
     */
    inline std::optional<Ids::SideId> sideOfDragTypes(std::vector<std::string> const& types)
    {
        for (auto const& type : types)
        {
            if (type.starts_with(Detail::sideDragTypePrefix))
                return Ids::makeSideId(type.substr(Detail::sideDragTypePrefix.size()));
        }
        return std::nullopt;
    }
}
