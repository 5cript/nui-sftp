#pragma once

#include <string>

namespace NuiFileExplorer
{
    /**
     * @brief What a side shows, such as the files of this machine. The application names the kinds, the file explorer
     *        only compares them: sides of one kind move and copy items between each other, items that go to another
     *        kind are transferred by the side they come from.
     */
    struct SideKind
    {
        /**
         * @brief Also ends the class "nui-file-grid-origin-<name>" of the elements that show the origin of the side.
         */
        std::string name{};

        friend bool operator==(SideKind const&, SideKind const&) = default;
    };
}
