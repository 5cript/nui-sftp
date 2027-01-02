#pragma once

#include <nui-file-explorer/side_kind.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <functional>
#include <string>

namespace NuiFileExplorer
{
    /**
     * @brief How the file explorer names a kind of side, and whether two columns can show it.
     */
    struct SideKindSettings
    {
        SideKind kind{};
        std::string label{};
        std::function<Nui::ElementRenderer()> icon{Nui::nil};
        /**
         * @brief Not empty when only one column can show this kind: the reason, shown on its disabled entry in the
         *        origin menu of the other column.
         */
        std::string onlyOnceReason{};
        /**
         * @brief Not empty while no column can start to show this kind: the reason, shown on its disabled entry in the
         *        origin menu.
         */
        std::string unavailableReason{};
    };
}
