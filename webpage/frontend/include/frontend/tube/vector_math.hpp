#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace NuiSftpPage::Tube
{
    struct Vector3
    {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
    };

    constexpr Vector3 operator+(Vector3 const& left, Vector3 const& right)
    {
        return {left.x + right.x, left.y + right.y, left.z + right.z};
    }
    constexpr Vector3 operator-(Vector3 const& left, Vector3 const& right)
    {
        return {left.x - right.x, left.y - right.y, left.z - right.z};
    }
    constexpr Vector3 operator*(Vector3 const& vector, float factor)
    {
        return {vector.x * factor, vector.y * factor, vector.z * factor};
    }

    constexpr float dot(Vector3 const& left, Vector3 const& right)
    {
        return left.x * right.x + left.y * right.y + left.z * right.z;
    }
    constexpr Vector3 cross(Vector3 const& left, Vector3 const& right)
    {
        return {
            left.y * right.z - left.z * right.y,
            left.z * right.x - left.x * right.z,
            left.x * right.y - left.y * right.x,
        };
    }
    inline Vector3 normalized(Vector3 const& vector)
    {
        auto const length = std::sqrt(dot(vector, vector));
        return length > 0.0f ? vector * (1.0f / length) : vector;
    }

    constexpr float mix(float start, float end, float amount)
    {
        return start + (end - start) * amount;
    }
    constexpr Vector3 mix(Vector3 const& start, Vector3 const& end, float amount)
    {
        return start + (end - start) * amount;
    }

    /**
     * @brief How far a value is on the way from start to end, 0 before and 1 behind it.
     */
    constexpr float span(float start, float end, float value)
    {
        return std::clamp((value - start) / (end - start), 0.0f, 1.0f);
    }
    /**
     * @brief The same with a soft start and end, as smoothstep of GLSL.
     */
    constexpr float smooth(float start, float end, float value)
    {
        auto const amount = span(start, end, value);
        return amount * amount * (3.0f - 2.0f * amount);
    }

    constexpr float radians(float degrees)
    {
        return degrees * std::numbers::pi_v<float> / 180.0f;
    }

    /**
     * @brief The three axes of a rotated frame.
     */
    struct Basis
    {
        Vector3 right{1.0f, 0.0f, 0.0f};
        Vector3 up{0.0f, 1.0f, 0.0f};
        Vector3 back{0.0f, 0.0f, 1.0f};
    };

    constexpr Vector3 operator*(Basis const& basis, Vector3 const& vector)
    {
        return basis.right * vector.x + basis.up * vector.y + basis.back * vector.z;
    }

    /**
     * @brief First a turn around the horizontal axis, then one around the vertical axis.
     *
     * @param pitch In radians, around the x axis.
     * @param turn In radians, around the y axis.
     */
    Basis rotation(float pitch, float turn);

    /**
     * @brief The frame of a camera that looks from one place to another.
     */
    Basis lookAt(Vector3 const& from, Vector3 const& to, Vector3 const& up);

    /**
     * @brief Turns one frame into another on the shortest way.
     *
     * @param amount 0 for start, 1 for end.
     */
    Basis slerp(Basis const& start, Basis const& end, float amount);

    /**
     * @brief Column by column, as OpenGL takes it.
     */
    using Matrix4 = std::array<float, 16u>;

    Matrix4 operator*(Matrix4 const& left, Matrix4 const& right);

    /**
     * @param fieldOfView The vertical angle in radians.
     * @param aspect Width by height.
     */
    Matrix4 perspective(float fieldOfView, float aspect, float near, float far);

    /**
     * @brief From the world into the view of a camera.
     */
    Matrix4 viewMatrix(Vector3 const& position, Basis const& orientation);
}
