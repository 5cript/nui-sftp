#pragma once

#include <frontend/tube/path.hpp>
#include <frontend/tube/vector_math.hpp>

#include <array>
#include <cstddef>

namespace NuiSftpPage::Tube
{
    /**
     * @brief How many files can be on their way at once.
     */
    inline constexpr std::size_t burstCount = 4u;

    /**
     * @brief The bytes of one file between two places outside of the tube.
     */
    struct Burst
    {
        Vector3 from{};
        Vector3 to{};
        /**
         * @brief The way of the first byte, 0 at the start and 1 at the end. Negative while nothing flies.
         */
        float head = -1.0f;
        bool isUpload = true;
    };

    struct Camera
    {
        Vector3 position{0.0f, 0.0f, 10.0f};
        Basis orientation{};
        /**
         * @brief The vertical angle in radians.
         */
        float fieldOfView = radians(35.0f);
    };

    /**
     * @brief Light at the end of the tube. The place is in clip coordinates, -1 to 1.
     */
    struct Glow
    {
        float x = 0.0f;
        float y = 0.0f;
        /**
         * @brief In heights of the view.
         */
        float radius = 0.0f;
        float strength = 0.0f;
    };

    /**
     * @brief Everything one picture of the tube depends on, apart from the theme.
     */
    struct SceneState
    {
        Path path{};
        Camera camera{};
        float tubeRadius = 0.4f;
        /**
         * @brief How far the end of the tube is opened, 0 to 1.
         */
        float flare = 0.0f;
        float headStrength = 1.0f;
        float visibility = 1.0f;
        /**
         * @brief 0 outside of the tube, 1 inside.
         */
        float inside = 0.0f;
        /**
         * @brief Where on the path the camera is. Far before the start while it is outside.
         */
        float cameraDistance = -50.0f;
        /**
         * @brief Brighter light while files are on their way, 0 to 1.
         */
        float flow = 0.0f;
        /**
         * @brief The share of fibres and bytes that are drawn. A small tube gets less.
         */
        float density = 1.0f;
        float time = 0.0f;
        Glow glow{};
        /**
         * @brief How much of the picture is taken back behind words at its lower end, 0 to 1.
         */
        float veil = 0.0f;
        /**
         * @brief The share of the height these words take.
         */
        float veilHeight = 0.5f;
        std::array<Burst, burstCount> bursts{};
    };
}
