#pragma once

#include <nui-file-explorer/side_id.hpp>
#include <nui-file-explorer/side_kind.hpp>

namespace NuiFileExplorer
{
    /**
     * @brief Tells a side from every other one and what kind of side it is. Its column is no part of this, a side
     *        can move to the other one.
     */
    struct SideIdentity
    {
        SideId id{};
        SideKind kind{};
    };
}
