#pragma once

#include <frontend/tube/scene_state.hpp>

#include <memory>

namespace NuiSftpPage::Tube
{
    /**
     * @brief Draws the tube with the WebGL context that is the current one. Has to be made anew for a new context.
     */
    class Scene
    {
      public:
        /**
         * @return Empty when the shaders cannot be used.
         */
        static std::unique_ptr<Scene> create();
        ~Scene();
        Scene(Scene const&) = delete;
        Scene& operator=(Scene const&) = delete;
        Scene(Scene&&) = delete;
        Scene& operator=(Scene&&) = delete;

        /**
         * @brief Where and how finely the scene is drawn.
         */
        struct Target
        {
            int width;
            int height;
            /**
             * @brief Pixels of the picture per pixel of the page.
             */
            float pixelRatio;
            bool isDark;
            /**
             * @brief The share of fibres and bytes a slow graphics card still draws.
             */
            float effort;
        };

        void draw(SceneState const& state, Target const& target);

        /**
         * @brief Takes over the font of the page once it is loaded.
         */
        void redrawGlyphs();

      private:
        struct Implementation;
        explicit Scene(std::unique_ptr<Implementation> implementation);

        std::unique_ptr<Implementation> impl_;
    };
}
