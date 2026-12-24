#pragma once

#include <nui-file-explorer/side_kind.hpp>

namespace NuiFileExplorer
{
    /**
     * @brief Who carries out a drop or paste of items from one side of a file explorer on another, or on itself.
     */
    enum class DropHandler
    {
        /**
         * @brief The side that takes the items moves or copies them.
         */
        TargetSide,
        /**
         * @brief The side the items come from transfers them.
         */
        SourceSide,
    };

    /**
     * @brief Who carries out a drop or paste from a side of the kind @p source on one of the kind @p target.
     */
    inline DropHandler dropHandlerOf(SideKind const& source, SideKind const& target)
    {
        return source == target ? DropHandler::TargetSide : DropHandler::SourceSide;
    }
}
