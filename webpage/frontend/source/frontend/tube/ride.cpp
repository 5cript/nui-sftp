#include <frontend/tube/ride.hpp>

#include <algorithm>
#include <cmath>

namespace NuiSftpPage::Tube
{
    namespace
    {
        // The plane of the tube is this high on the first screen.
        constexpr float worldHeight = 10.0f;
        constexpr float outerFieldOfView = 35.0f;
        constexpr Vector3 towardsViewer{0.0f, 0.0f, 1.0f};

        float outerDistance()
        {
            return worldHeight / 2.0f / std::tan(radians(outerFieldOfView) / 2.0f);
        }

        // The teal light of the backdrop, in clip coordinates. The light of the tube goes there in the end.
        constexpr float backdropLightX = 1.24f;
        constexpr float backdropLightY = 0.32f;

        constexpr float insideRadius = 0.44f;
        constexpr float diveEnd = 0.17f;
        constexpr float flightStart = 0.13f;
        constexpr float flightEnd = 0.9f;
        constexpr float startBefore = 1.5f;
        constexpr float endBehind = 5.0f;
    }

    void Ride::setOutline(Outline const& outline, ViewSize const& view)
    {
        view_ = view;
        auto const scale = worldHeight / view.height;
        halfWidth_ = (outline.right - outline.left) / 2.0f * scale;
        bottom_ = worldHeight / 2.0f - outline.bottom * scale;
        top_ = worldHeight / 2.0f - outline.top * scale;
        tubeRadius_ = outline.radius * scale;
        centerX_ = ((outline.left + outline.right) / 2.0f - view.width / 2.0f) * scale;
        bendRadius_ = std::min(halfWidth_, (top_ - bottom_) * 0.72f);
    }

    void Ride::compose(Moment const& moment, SceneState& state) const
    {
        auto const progress = moment.progress;
        auto const dive = smooth(0.0f, diveEnd, progress);
        auto const growth = smooth(0.17f, 0.4f, progress);
        auto const height = top_ - bottom_;

        // Inside the tube becomes longer and winds.
        auto& path = state.path;
        path.halfWidth = mix(halfWidth_, std::max(halfWidth_, 6.0f) * 1.7f, growth);
        path.bottom = bottom_;
        path.top = bottom_ + height * mix(1.0f, 2.1f, growth);
        path.bendRadius = mix(bendRadius_, std::min(path.halfWidth, height * 2.1f * 0.8f), growth);
        path.wave = growth * 0.9f;
        path.center = {centerX_, (path.bottom + path.top) / 2.0f, 0.0f};
        path.orientation = rotation(-moment.pointerY * 0.06f * (1.0f - dive), moment.pointerX * 0.1f * (1.0f - dive));
        auto const length = path.length();

        state.tubeRadius = mix(tubeRadius_, insideRadius, smooth(0.05f, 0.2f, progress));
        state.flare = smooth(0.34f, 0.5f, progress);
        state.headStrength = 1.0f;
        state.inside = smooth(0.14f, 0.2f, progress);
        state.visibility = 1.0f - smooth(0.78f, 0.9f, progress);
        state.density = mix(view_.width < 760.0f ? 0.42f : (view_.width < 1001.0f ? 0.7f : 1.0f), 1.0f, state.inside);

        auto const distance = mix(-startBefore, length + endBehind, span(flightStart, flightEnd, progress));
        state.cameraDistance = progress > 0.12f ? std::max(distance, -0.1f) : -50.0f;

        // Inside the camera looks along the path. Before that it leans back and dives in.
        auto const onPath = path.at(distance);
        auto const ahead = path.at(distance + mix(3.0f, 1.3f, growth));
        auto const inner = lookAt(onPath, ahead, towardsViewer);
        Vector3 const outerPlace{moment.pointerX * 0.25f, moment.pointerY * 0.15f, outerDistance()};
        auto& camera = state.camera;
        camera.position = mix(outerPlace, onPath, dive);
        if (view_.width < view_.height)
            // The tube stands low there, the camera goes down first to keep it in view.
            camera.position.y = mix(outerPlace.y, onPath.y, smooth(0.0f, 0.1f, progress));
        camera.position.z = mix(outerPlace.z, onPath.z, smooth(0.0f, 0.15f, progress));
        camera.orientation = slerp(Basis{}, inner, smooth(0.03f, diveEnd, progress));
        auto const innerFieldOfView = view_.width < view_.height ? 92.0f : 80.0f;
        camera.fieldOfView = radians(mix(outerFieldOfView, innerFieldOfView, smooth(0.04f, 0.2f, progress)));

        auto const exit = sight(state, length + 1.5f, 0.0f, 0.0f);
        auto const leaving = smooth(0.76f, 0.95f, progress);
        auto const exitX = exit ? exit->x / view_.width * 2.0f - 1.0f : 0.0f;
        auto const exitY = exit ? 1.0f - exit->y / view_.height * 2.0f : 0.0f;
        state.glow = {
            .x = mix(std::clamp(exitX, -1.0f, 1.0f), backdropLightX, leaving),
            .y = mix(std::clamp(exitY, -1.0f, 1.0f), backdropLightY, leaving),
            // On a narrow screen the same light would fill everything.
            .radius =
                mix(0.1f, 0.9f, smooth(0.6f, 0.95f, progress)) * std::clamp(view_.width / view_.height, 0.5f, 1.0f),
            .strength = 0.4f * smooth(0.6f, 0.8f, progress) * (1.0f - smooth(0.84f, 1.0f, progress)),
        };
    }

    Vector3 Ride::worldAt(float x, float y) const
    {
        auto const scale = worldHeight / view_.height;
        return {(x - view_.width / 2.0f) * scale, worldHeight / 2.0f - y * scale, 0.0f};
    }

    std::optional<Sighting> Ride::sight(SceneState const& state, float distance, float side, float up) const
    {
        auto const& [position, orientation, fieldOfView] = state.camera;
        auto const sideways = cross(state.path.directionAt(distance), towardsViewer);
        auto const place = state.path.at(distance) + sideways * side + towardsViewer * up - position;

        constexpr float nearest = 0.05f;
        auto const depth = -dot(orientation.back, place);
        if (depth < nearest)
            return std::nullopt;
        auto const scale = view_.height / 2.0f / std::tan(fieldOfView / 2.0f) / depth;
        return Sighting{
            .x = view_.width / 2.0f + dot(orientation.right, place) * scale,
            .y = view_.height / 2.0f - dot(orientation.up, place) * scale,
            .depth = depth,
        };
    }

    void composeLogo(SceneState& state, ViewSize const& view, float pitch, float turn)
    {
        // So much of the canvas is left around the logo that it never touches the edge while it turns.
        constexpr float share = 0.9f;
        auto const size = worldHeight * share * std::min(1.0f, view.width / view.height);

        auto& path = state.path;
        path.halfWidth = size * 0.25f;
        path.bendRadius = size * 0.25f;
        path.bottom = -size * 0.36f;
        path.top = size * 0.36f;
        path.wave = 0.0f;
        // The arrowhead on the right hangs below the path.
        path.center = {0.0f, size * 0.06f, 0.0f};
        path.orientation = rotation(pitch, turn);

        state.tubeRadius = size * 0.075f;
        state.density = view.width < 300.0f ? 0.5f : 0.8f;
        state.camera = {.position = {0.0f, 0.0f, outerDistance()}};
    }
}
