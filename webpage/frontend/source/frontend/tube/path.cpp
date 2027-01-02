#include <frontend/tube/path.hpp>

namespace NuiSftpPage::Tube
{
    namespace
    {
        constexpr float quarterTurn = std::numbers::pi_v<float> / 2.0f;
        // The shaders have the same number.
        constexpr float waveFrequency = 0.32f;

        Vector3 inPlane(Path const& path, float distance)
        {
            auto const leg = path.legLength();
            auto const bend = quarterTurn * path.bendRadius;
            auto const shoulder = path.top - path.bendRadius;
            auto const flat = 2.0f * (path.halfWidth - path.bendRadius);

            if (distance < leg)
                return {-path.halfWidth, path.bottom + distance, 0.0f};
            distance -= leg;
            if (distance < bend)
            {
                auto const angle = distance / path.bendRadius;
                return {
                    -path.halfWidth + path.bendRadius * (1.0f - std::cos(angle)),
                    shoulder + path.bendRadius * std::sin(angle),
                    0.0f,
                };
            }
            distance -= bend;
            if (distance < flat)
                return {-path.halfWidth + path.bendRadius + distance, path.top, 0.0f};
            distance -= flat;
            if (distance < bend)
            {
                auto const angle = distance / path.bendRadius;
                return {
                    path.halfWidth - path.bendRadius * (1.0f - std::sin(angle)),
                    shoulder + path.bendRadius * std::cos(angle),
                    0.0f,
                };
            }
            return {path.halfWidth, shoulder - (distance - bend), 0.0f};
        }
    }

    float Path::legLength() const
    {
        return top - bendRadius - bottom;
    }

    float Path::length() const
    {
        return 2.0f * legLength() + 2.0f * quarterTurn * bendRadius + 2.0f * (halfWidth - bendRadius);
    }

    Vector3 Path::at(float distance) const
    {
        auto place = inPlane(*this, distance);
        place.y -= (bottom + top) / 2.0f;
        place.z += wave * std::sin(distance * waveFrequency);
        return center + orientation * place;
    }

    Vector3 Path::directionAt(float distance) const
    {
        constexpr float step = 0.03f;
        return normalized(at(distance + step) - at(distance - step));
    }
}
