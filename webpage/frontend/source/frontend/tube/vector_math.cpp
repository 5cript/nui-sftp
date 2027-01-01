#include <frontend/tube/vector_math.hpp>

#include <cstddef>

namespace NuiSftpPage::Tube
{
    namespace
    {
        struct Quaternion
        {
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
            float w = 1.0f;
        };

        // The largest component is found first, so that the division never goes by a value near zero.
        Quaternion toQuaternion(Basis const& basis)
        {
            auto const& [right, up, back] = basis;
            auto const trace = right.x + up.y + back.z;
            if (trace > 0.0f)
            {
                auto const scale = 2.0f * std::sqrt(trace + 1.0f);
                return {
                    (up.z - back.y) / scale,
                    (back.x - right.z) / scale,
                    (right.y - up.x) / scale,
                    scale / 4.0f,
                };
            }
            if (right.x > up.y && right.x > back.z)
            {
                auto const scale = 2.0f * std::sqrt(1.0f + right.x - up.y - back.z);
                return {
                    scale / 4.0f,
                    (up.x + right.y) / scale,
                    (back.x + right.z) / scale,
                    (up.z - back.y) / scale,
                };
            }
            if (up.y > back.z)
            {
                auto const scale = 2.0f * std::sqrt(1.0f + up.y - right.x - back.z);
                return {
                    (up.x + right.y) / scale,
                    scale / 4.0f,
                    (back.y + up.z) / scale,
                    (back.x - right.z) / scale,
                };
            }
            auto const scale = 2.0f * std::sqrt(1.0f + back.z - right.x - up.y);
            return {
                (back.x + right.z) / scale,
                (back.y + up.z) / scale,
                scale / 4.0f,
                (right.y - up.x) / scale,
            };
        }

        Basis toBasis(Quaternion const& turn)
        {
            auto const& [x, y, z, w] = turn;
            return {
                .right = {1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w)},
                .up = {2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w)},
                .back = {2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y)},
            };
        }
    }

    Basis rotation(float pitch, float turn)
    {
        auto const [pitchSine, pitchCosine] = std::pair{std::sin(pitch), std::cos(pitch)};
        auto const [turnSine, turnCosine] = std::pair{std::sin(turn), std::cos(turn)};
        return {
            .right = {turnCosine, 0.0f, -turnSine},
            .up = {turnSine * pitchSine, pitchCosine, turnCosine * pitchSine},
            .back = {turnSine * pitchCosine, -pitchSine, turnCosine * pitchCosine},
        };
    }

    Basis lookAt(Vector3 const& from, Vector3 const& to, Vector3 const& up)
    {
        auto const back = normalized(from - to);
        auto const right = normalized(cross(up, back));
        return {.right = right, .up = cross(back, right), .back = back};
    }

    Basis slerp(Basis const& start, Basis const& end, float amount)
    {
        auto const first = toQuaternion(start);
        auto second = toQuaternion(end);
        auto cosine = first.x * second.x + first.y * second.y + first.z * second.z + first.w * second.w;
        if (cosine < 0.0f)
        {
            second = {-second.x, -second.y, -second.z, -second.w};
            cosine = -cosine;
        }

        constexpr float nearlyEqual = 0.9995f;
        auto firstShare = 1.0f - amount;
        auto secondShare = amount;
        if (cosine < nearlyEqual)
        {
            auto const angle = std::acos(cosine);
            firstShare = std::sin(firstShare * angle) / std::sin(angle);
            secondShare = std::sin(secondShare * angle) / std::sin(angle);
        }

        Quaternion const between{
            first.x * firstShare + second.x * secondShare,
            first.y * firstShare + second.y * secondShare,
            first.z * firstShare + second.z * secondShare,
            first.w * firstShare + second.w * secondShare,
        };
        auto const length =
            std::sqrt(between.x * between.x + between.y * between.y + between.z * between.z + between.w * between.w);
        return toBasis({between.x / length, between.y / length, between.z / length, between.w / length});
    }

    Matrix4 operator*(Matrix4 const& left, Matrix4 const& right)
    {
        Matrix4 result{};
        for (std::size_t column = 0u; column < 4u; ++column)
        {
            for (std::size_t row = 0u; row < 4u; ++row)
            {
                for (std::size_t index = 0u; index < 4u; ++index)
                    result[column * 4u + row] += left[index * 4u + row] * right[column * 4u + index];
            }
        }
        return result;
    }

    Matrix4 perspective(float fieldOfView, float aspect, float near, float far)
    {
        auto const focal = 1.0f / std::tan(fieldOfView / 2.0f);
        Matrix4 result{};
        result[0u] = focal / aspect;
        result[5u] = focal;
        result[10u] = (far + near) / (near - far);
        result[11u] = -1.0f;
        result[14u] = 2.0f * far * near / (near - far);
        return result;
    }

    Matrix4 viewMatrix(Vector3 const& position, Basis const& orientation)
    {
        auto const& [right, up, back] = orientation;
        return {
            right.x,
            up.x,
            back.x,
            0.0f,
            right.y,
            up.y,
            back.y,
            0.0f,
            right.z,
            up.z,
            back.z,
            0.0f,
            -dot(right, position),
            -dot(up, position),
            -dot(back, position),
            1.0f,
        };
    }
}
