#pragma once

#include <frontend/tube/scene_state.hpp>

#include <optional>

namespace NuiSftpPage::Tube
{
    /**
     * @brief The tube from the outside in pixels of its canvas, from the upper left corner.
     */
    struct Outline
    {
        float left = 0.0f;
        float right = 0.0f;
        /**
         * @brief Where the open end on the left is.
         */
        float bottom = 0.0f;
        float top = 0.0f;
        float radius = 0.0f;
    };

    struct ViewSize
    {
        float width = 1.0f;
        float height = 1.0f;
    };

    /**
     * @brief A point of the tube as the camera sees it, in pixels of the canvas.
     */
    struct Sighting
    {
        float x;
        float y;
        /**
         * @brief How far it is away from the camera.
         */
        float depth;
    };

    /**
     * @brief Moves the camera from the first screen into the left end of the tube, through it, and out of its other
     * end.
     */
    class Ride
    {
      public:
        struct Moment
        {
            /**
             * @brief 0 on the first screen, 1 when the light of the end is gone.
             */
            float progress = 0.0f;
            /**
             * @brief Where the pointer is, -1 to 1 in both directions.
             */
            float pointerX = 0.0f;
            float pointerY = 0.0f;
        };

        void setOutline(Outline const& outline, ViewSize const& view);

        void compose(Moment const& moment, SceneState& state) const;

        /**
         * @brief The place in the world that lies behind a pixel of the first screen.
         */
        Vector3 worldAt(float x, float y) const;

        /**
         * @brief Where something next to the middle of the tube is on the screen.
         *
         * @param distance Along the path.
         * @param side To the left and right of the path.
         * @param up Above the path.
         * @return Empty when it is behind the camera.
         */
        std::optional<Sighting> sight(SceneState const& state, float distance, float side, float up) const;

      private:
        ViewSize view_{};
        float halfWidth_ = 4.0f;
        float bottom_ = -2.0f;
        float top_ = 3.0f;
        float bendRadius_ = 2.0f;
        float tubeRadius_ = 0.4f;
        float centerX_ = 0.0f;
    };

    /**
     * @brief Shows the tube as the logo, a little turned.
     *
     * @param view The canvas the logo fills.
     * @param turn In radians, around the upright axis.
     */
    void composeLogo(SceneState& state, ViewSize const& view, float pitch, float turn);
}
