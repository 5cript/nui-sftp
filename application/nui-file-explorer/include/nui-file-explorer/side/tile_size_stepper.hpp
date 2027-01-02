#pragma once

#include <nui-file-explorer/texts.hpp>
#include <nui-file-explorer/tile_size.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <functional>

namespace NuiFileExplorer
{
    /**
     * @brief What the tile size row of the View menu shows and whom it tells about a pick.
     */
    struct TileSizeStepperOptions
    {
        Nui::Observed<TileSize>& tileSize;
        Texts::ViewMenu const& texts;
        /**
         * @brief Called with the size the user picked. Storing it is left to the callee.
         */
        std::function<void(TileSize)> onPick;
    };

    /**
     * @brief The tile size row of the View menu: a caption with the current size, a step down, one square per size
     * and a step up.
     */
    Nui::ElementRenderer tileSizeStepper(TileSizeStepperOptions options);
}
