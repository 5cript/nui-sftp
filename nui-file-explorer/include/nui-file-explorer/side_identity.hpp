#pragma once

#include <nui-file-explorer/side_id.hpp>

namespace NuiFileExplorer
{
    /**
     * @brief Which machine a side shows.
     */
    enum class SideOrigin
    {
        Local,
        Remote
    };

    /**
     * @brief Tells a side from every other one and what kind of side it is. Its column is no part of this, a side
     *        can move to the other one.
     */
    struct SideIdentity
    {
        /**
         * @brief Unique across all file explorers, also those of other sessions.
         */
        SideId id{};
        SideOrigin origin{SideOrigin::Local};
    };
}
