#pragma once

#include <frontend/tube/vector_math.hpp>

namespace NuiSftpPage::Tube
{
    /**
     * @brief The line the tube follows: up on the left, over the top and down on the right, as the "n" of the logo.
     *
     * Distances run along the line, 0 is the open end at the lower left. Behind both ends the line goes on straight.
     * The shaders compute the same line from the same numbers, see shaders.cpp.
     */
    struct Path
    {
        float halfWidth = 4.0f;
        float bottom = -2.0f;
        float top = 3.0f;
        float bendRadius = 2.0f;
        /**
         * @brief How far the line leaves its plane, in waves along its length.
         */
        float wave = 0.0f;
        Vector3 center{};
        Basis orientation{};

        float legLength() const;
        float length() const;
        /**
         * @brief The place of a distance in the world.
         */
        Vector3 at(float distance) const;
        /**
         * @brief Where the line goes at a distance.
         */
        Vector3 directionAt(float distance) const;
    };
}
