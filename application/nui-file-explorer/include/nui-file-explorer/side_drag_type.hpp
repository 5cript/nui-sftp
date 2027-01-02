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
     * @brief What a drag from elsewhere brings, as far as its data types tell.
     */
    enum class ForeignDrag
    {
        Files,
        /** @brief A link to a web page, which no side takes. */
        Link,
        /** @brief Only the drop shows it, a dragged text may turn out to be a path. */
        Unknown,
    };

    /**
     * @param listsFiles Whether the browser engine gives dragged files the type "Files". One that does not only says
     *        that there are addresses, which may be those of files.
     */
    inline ForeignDrag foreignDragOf(std::vector<std::string> const& types, bool listsFiles)
    {
        if (std::ranges::contains(types, "Files"))
            return ForeignDrag::Files;
        if (!std::ranges::contains(types, "text/uri-list"))
            return ForeignDrag::Unknown;
        return listsFiles ? ForeignDrag::Link : ForeignDrag::Files;
    }
}
