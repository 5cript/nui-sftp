#pragma once

#include <frontend/tube/scene_state.hpp>

#include <functional>
#include <memory>
#include <string>

namespace NuiSftpPage::Tube
{
    /**
     * @brief A canvas the tube is drawn on, and the loop that draws it.
     *
     * Draws only while the canvas is in view and the tab is shown. A slow graphics card gets fewer pixels, not fewer
     * frames. After a lost context everything is made again.
     */
    class Stage
    {
      public:
        struct Frame
        {
            /**
             * @brief Seconds since the last picture, never more than a twentieth.
             */
            float elapsed;
            /**
             * @brief Seconds the stage has been moving.
             */
            float time;
            /**
             * @brief The size of the canvas in pixels of the page.
             */
            float width;
            float height;
        };

        struct Options
        {
            /**
             * @brief The id of a canvas in the document.
             */
            std::string canvasId;
            /**
             * @brief Composes the next picture. Also the place to move other elements along with it.
             */
            std::function<void(Frame const&, SceneState&)> compose;
            /**
             * @brief Called when the tube can be drawn no more, or again.
             */
            std::function<void(bool)> onAvailable;
            bool isDark = true;
        };

        explicit Stage(Options options);
        ~Stage();
        Stage(Stage const&) = delete;
        Stage& operator=(Stage const&) = delete;
        Stage(Stage&&) = delete;
        Stage& operator=(Stage&&) = delete;

        /**
         * @brief False when the browser has no WebGL 2. Nothing is drawn then.
         */
        bool isAvailable() const;

        void setDark(bool isDark);

        /**
         * @brief A still stage only draws when it is asked to.
         */
        void setStill(bool isStill);

        /**
         * @brief Draws one picture as soon as possible, also on a still stage.
         */
        void invalidate();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
