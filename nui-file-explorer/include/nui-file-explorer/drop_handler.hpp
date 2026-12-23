#pragma once

#include <nui-file-explorer/side_identity.hpp>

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

    inline DropHandler dropHandlerOf(SideIdentity const& source, SideIdentity const& target)
    {
        return source.id == target.id || source.kind == target.kind ? DropHandler::TargetSide : DropHandler::SourceSide;
    }
}
