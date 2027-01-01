#pragma once

#include <frontend/tube/graphics.hpp>

namespace NuiSftpPage::Tube
{
    /**
     * @brief The sixteen hexadecimal digits in one row of a texture, drawn by the browser with the font of the page.
     */
    class GlyphAtlas
    {
      public:
        GlyphAtlas();

        /**
         * @brief Draws the digits again, for a font that has been loaded in the meantime.
         */
        void redraw();

        void bind() const;

      private:
        Texture texture_;
    };
}
