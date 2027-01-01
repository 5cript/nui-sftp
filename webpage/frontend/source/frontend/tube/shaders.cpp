#include <frontend/tube/shaders.hpp>

namespace NuiSftpPage::Tube::Shaders
{
    namespace
    {
        // The block has the layout of SceneBlock in scene.cpp, the path is the one of path.cpp.
        constexpr char const* common = R"glsl(
precision highp float;

layout(std140) uniform Scene {
    mat4 viewProjection;
    vec4 cameraRight;
    vec4 cameraUp;
    vec4 cameraPlace;
    vec4 pathRight;
    vec4 pathUp;
    vec4 pathBack;
    vec4 pathCenter;      // w: wave
    vec4 pathShape;       // half width, bottom, top, bend radius
    vec4 tube;            // length, radius, flare, strength of the arrowheads
    vec4 localColor;      // w: 1 on a light ground
    vec4 remoteColor;     // w: visibility
    vec4 inkColor;        // w: density
    vec4 screen;          // width, height, pixel ratio, time
    vec4 journey;         // inside, distance of the camera, flow
    vec4 glow;            // place, radius, strength
    vec4 veil;            // how much is taken back behind the words, upper end as a share of the height
    vec4 burstHeads;
    vec4 burstDirections;
    vec4 burstFrom[4];
    vec4 burstTo[4];
};

const float quarterTurn = 1.5707963;
const float flareStart = 2.4;
const float flareReach = 7.0;

// As smoothstep, whose result is undefined when it goes downwards.
float ramp(float from, float to, float value) {
    float amount = clamp((value - from) / (to - from), 0.0, 1.0);
    return amount * amount * (3.0 - 2.0 * amount);
}

bool onLightGround() { return localColor.w > 0.5; }

vec3 tintAt(float distance) {
    return mix(localColor.rgb, remoteColor.rgb, smoothstep(0.16, 0.62, distance / tube.x));
}

#ifdef FRAGMENT
// The words of the ride stand in the lower part of the picture.
float unveiled() {
    return 1.0 - veil.x * ramp(veil.y, veil.y * 0.45, gl_FragCoord.y / screen.y);
}
#endif

// Premultiplied. On a dark ground the alpha is the brightness, so that light never covers what it does not outshine.
vec4 glaze(vec3 color, float strength) {
    if (onLightGround()) {
        float alpha = clamp(strength, 0.0, 1.0);
        return vec4(min(color, 1.0) * alpha, alpha);
    }
    vec3 light = clamp(color * strength, 0.0, 1.0);
    return vec4(light, max(light.r, max(light.g, light.b)));
}
)glsl";

        constexpr char const* path = R"glsl(
vec3 inPlane(float distance) {
    float halfWidth = pathShape.x, top = pathShape.z, bend = pathShape.w;
    float leg = top - bend - pathShape.y, arc = quarterTurn * bend, flatPart = 2.0 * (halfWidth - bend);
    float shoulder = top - bend;
    if (distance < leg) return vec3(-halfWidth, pathShape.y + distance, 0.0);
    distance -= leg;
    if (distance < arc) {
        float angle = distance / bend;
        return vec3(-halfWidth + bend * (1.0 - cos(angle)), shoulder + bend * sin(angle), 0.0);
    }
    distance -= arc;
    if (distance < flatPart) return vec3(-halfWidth + bend + distance, top, 0.0);
    distance -= flatPart;
    if (distance < arc) {
        float angle = distance / bend;
        return vec3(halfWidth - bend * (1.0 - sin(angle)), shoulder + bend * cos(angle), 0.0);
    }
    return vec3(halfWidth, shoulder - (distance - arc), 0.0);
}

vec3 turned(vec3 place) { return pathRight.xyz * place.x + pathUp.xyz * place.y + pathBack.xyz * place.z; }

vec3 placeAt(float distance) {
    vec3 place = inPlane(distance);
    place.y -= 0.5 * (pathShape.y + pathShape.z);
    place.z += pathCenter.w * sin(distance * 0.32);
    return pathCenter.xyz + turned(place);
}

struct Ring { vec3 place, along, outward, sideways; };

Ring ringAt(float distance) {
    Ring ring;
    ring.place = placeAt(distance);
    ring.along = normalize(placeAt(distance + 0.03) - placeAt(distance - 0.03));
    ring.outward = normalize(cross(pathBack.xyz, ring.along));
    ring.sideways = cross(ring.along, ring.outward);
    return ring;
}

vec3 around(Ring ring, float angle) { return ring.outward * cos(angle) + ring.sideways * sin(angle); }

// The end of the tube opens like a bell once the camera is on its way there.
float radiusAt(float distance) {
    float open = max(0.0, distance - tube.x + flareStart);
    return tube.y * (1.0 + tube.z * 0.3 * open * open);
}
)glsl";

        std::string vertexStart(char const* definitions = "")
        {
            return std::string{"#version 300 es\n"} + definitions + common + path;
        }

        std::string fragmentStart()
        {
            return std::string{"#version 300 es\n#define FRAGMENT\n"} + common;
        }

        constexpr char const* glassVertex = R"glsl(
layout(location = 0) in vec4 ringPoint;  // part, along, radius, angle
layout(location = 1) in vec2 slope;      // the normal of the outline, outward and along
uniform vec4 shell;                      // offset in the world, factor of the radius
out vec3 vNormal;
out vec3 vPlace;
out float vDistance;
out float vPart;

void main() {
    bool isHead = ringPoint.x > 0.5;
    float start = ringPoint.x < 1.5 ? (pathShape.z - pathShape.w - pathShape.y) * 0.36 : tube.x;
    float distance = isHead
        ? start + ringPoint.y * tube.y
        : ringPoint.y * (tube.x + tube.z * 1.6);
    Ring ring = ringAt(distance);
    vec3 outward = around(ring, ringPoint.w);
    float radius = isHead ? tube.y : radiusAt(distance);
    vPlace = ring.place + outward * radius * (ringPoint.z + shell.w - 1.0) + shell.xyz;
    vNormal = normalize(outward * slope.x + ring.along * slope.y);
    vDistance = distance;
    vPart = ringPoint.x;
    gl_Position = viewProjection * vec4(vPlace, 1.0);
}
)glsl";

        constexpr char const* glassFragment = R"glsl(
in vec3 vNormal;
in vec3 vPlace;
in float vDistance;
in float vPart;
uniform float layer;  // 0: the far side of the glass, 1: the near side, 2: shadow or shine around the tube
out vec4 color;

void main() {
    vec3 normal = normalize(vNormal);
    vec3 view = cameraPlace.xyz - vPlace;
    float away = length(view);
    view /= away;
    float facing = abs(dot(normal, view));
    float grazing = 1.0 - facing;
    bool isHead = vPart > 0.5;
    vec3 tint = vPart > 0.5 && vPart < 1.5 ? localColor.rgb : tintAt(vDistance);
    float inside = journey.x;
    float strength = remoteColor.w * (isHead ? (vPart < 1.5 ? 1.0 : tube.w) * (1.0 - inside) : 1.0);

    if (layer > 1.5) {
        // Only as long as the tube is seen from afar, and not where it ends.
        strength *= (1.0 - inside) * smoothstep(4.0, 12.0, away);
        strength *= isHead ? smoothstep(0.25, 0.7, facing)
                           : smoothstep(0.0, 1.6, vDistance) * ramp(tube.x + 0.4, tube.x - 1.0, vDistance);
        color = onLightGround() ? glaze(tint * 0.32, pow(facing, 2.6) * strength * 0.17)
                                : glaze(tint, pow(facing, 3.0) * strength * 0.13);
        return;
    }

    float rim = pow(grazing, 2.4);
    float edge = pow(grazing, 7.0);
    // The glass has a thickness: its inner side draws a second line next to the outline.
    float across = sqrt(max(0.0, 1.0 - facing * facing));
    float innerWall = isHead ? 0.0 : exp(-pow((across - 0.87) / 0.034, 2.0));
    vec3 seen = reflect(-view, dot(normal, view) < 0.0 ? -normal : normal);
    float window = smoothstep(0.55, 0.98, dot(seen, normalize(vec3(-0.45, 0.75, 0.5))));
    float strip = smoothstep(0.93, 0.985, dot(seen, normalize(vec3(0.75, 0.25, 0.62))));
    vec3 film = 0.5 + 0.5 * cos(6.2831 * (vec3(0.0, 0.33, 0.67) + grazing * 1.2 + vDistance * 0.03));
    bool isNear = layer > 0.5;
    // What is right in front of the camera would only be a flat field of colour.
    float clear = smoothstep(0.25, 2.2, away);

    vec4 outside;
    if (onLightGround()) {
        vec3 deep = mix(tint * 0.86, tint * 0.5, clamp(rim + edge, 0.0, 1.0));
        float body = isNear ? 0.1 + rim * 0.8 + innerWall * 0.34 : 0.07 + rim * 0.34;
        if (isHead) body += 0.12;
        float white = isNear ? clamp(window * 0.5 + strip * 0.9 + pow(facing, 4.0) * 0.16, 0.0, 1.0) : 0.0;
        vec4 base = glaze(mix(deep, film * tint, edge * 0.25), body);
        outside = vec4(vec3(white), white) + base * (1.0 - white);
    } else {
        vec3 light = tint * (rim * 1.05 + 0.05 + innerWall * 0.24) + mix(tint, film, 0.35) * edge * 0.9;
        if (isHead) light += tint * 0.05;
        light += (inkColor.rgb * 0.75 + tint * 0.25) * (window * 0.3 + strip * 0.62);
        if (!isNear) light *= 0.34;
        outside = glaze(light, 1.0 + journey.z * 0.2);
    }

    // From the inside only waves of light show where the wall is.
    float ahead = vDistance - journey.y;
    float visible = smoothstep(0.0, 1.4, ahead) * ramp(13.0, 3.0, ahead);
    float wave = pow(0.5 + 0.5 * sin(vDistance * 2.6 - screen.w * 1.4), 24.0);
    float wall = (0.05 + wave * (onLightGround() ? 0.3 : 0.28) + rim * 0.26) * visible;
    vec4 within = isHead ? vec4(0.0) : glaze(onLightGround() ? tint * 0.9 : tint, wall);

    color = mix(outside * clear, within, inside) * strength * unveiled();
}
)glsl";

        constexpr char const* fibreVertex = R"glsl(
layout(location = 0) in vec2 corner;  // along, side
layout(location = 1) in vec4 fibre;   // angle, radius, seed, speed and direction
out float vSide;
out float vDistance;
out float vSeed;
out float vSpeed;
out vec3 vTint;

vec3 strandAt(float distance) {
    Ring ring = ringAt(distance);
    float angle = fibre.x + distance * 0.34 + 0.5 * sin(distance * 0.5 + fibre.z * 9.0 + screen.w * 0.25);
    float reach = radiusAt(distance) * fibre.y * (0.86 + 0.14 * sin(distance * 0.8 + fibre.z * 20.0));
    return ring.place + around(ring, angle) * reach;
}

void main() {
    float distance = mix(-0.02, 1.0, corner.x) * tube.x + corner.x * tube.z * flareReach;
    distance = max(distance, journey.y + 0.1);
    vec4 here = viewProjection * vec4(strandAt(distance), 1.0);
    vec4 next = viewProjection * vec4(strandAt(distance + 0.08), 1.0);
    vec2 direction = normalize((next.xy / max(next.w, 0.01) - here.xy / max(here.w, 0.01)) * screen.xy + 1e-5);
    float outer = onLightGround() ? 1.9 + 1.3 * fibre.z : 2.1 + 1.5 * fibre.z;
    float width = screen.z * mix(outer, clamp(9.0 / max(here.w, 0.2), 1.6, 22.0), journey.x);
    here.xy += vec2(-direction.y, direction.x) * corner.y * width / screen.xy * here.w;
    vSide = corner.y;
    vDistance = distance;
    vSeed = fibre.z;
    vSpeed = fibre.w;
    vTint = tintAt(distance);
    gl_Position = here;
}
)glsl";

        constexpr char const* fibreFragment = R"glsl(
in float vSide;
in float vDistance;
in float vSeed;
in float vSpeed;
in vec3 vTint;
out vec4 color;

void main() {
    float inside = journey.x;
    float phase = fract(sign(vSpeed) * vDistance * 0.17
        - screen.w * (0.16 + 0.2 * abs(vSpeed)) * (1.0 + inside * 0.6) + vSeed * 13.0);
    float pulse = pow(phase, 9.0) * ramp(1.0, 0.985, phase);
    float line = exp(-vSide * vSide * 3.2) - 0.04;
    float ahead = vDistance - journey.y;
    float ends = smoothstep(-0.02, 0.03, vDistance / tube.x)
        * mix(ramp(1.005, 0.97, vDistance / tube.x), ramp(flareReach * mix(0.2, 1.0, vSeed * vSeed), 0.3, vDistance - tube.x), tube.z);
    float fade = mix(1.0, smoothstep(0.0, 0.9, ahead) * ramp(17.0, 5.0, ahead), inside) * ends;
    // In the open they would be a tangle of thin lines.
    fade *= mix(1.0, ramp(-0.5, -4.5, journey.y - tube.x), tube.z);
    float rest = (onLightGround() ? 0.2 : 0.11) + 0.1 * journey.z;
    float strength = (rest + pulse * (0.9 + journey.z * 0.25)) * line * fade * remoteColor.w;
    strength *= mix(mix(0.6, 1.0, inkColor.w), 1.0, inside);
    vec3 tint = onLightGround() ? vTint * 0.86 : mix(vTint, inkColor.rgb, pulse * 0.34);
    color = glaze(tint, strength * unveiled());
}
)glsl";

        constexpr char const* byteVertex = R"glsl(
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 spot;     // place in the stream, angle, radius, seed
layout(location = 2) in vec2 content;  // value of the byte, number of the burst
out vec2 vCorner;
out float vStrength;
out vec3 vTint;
flat out vec2 vDigits;

void main() {
    vCorner = corner * 0.5 + 0.5;
    vDigits = vec2(floor(content.x / 16.0), mod(content.x, 16.0));
    float size = tube.y * 0.17 * (0.65 + 0.7 * spot.w);
    float inside = journey.x;
    vec3 place;
#ifdef BURST
    int number = int(content.y + 0.5);
    vec3 from = burstFrom[number].xyz, to = burstTo[number].xyz;
    float way = burstHeads[number] - spot.x * 0.36;
    float middle = clamp((way - 0.13) / 0.74, 0.0, 1.0);
    float distance = burstDirections[number] > 0.0 ? middle * tube.x : (1.0 - middle) * tube.x;
    Ring ring = ringAt(distance);
    place = ring.place + around(ring, spot.y + distance * 0.5) * tube.y * spot.z * 0.8;
    float leaving = smoothstep(0.0, 0.13, way), arriving = smoothstep(0.87, 1.0, way);
    vec3 scatter = vec3(cos(spot.y), sin(spot.y), 0.0) * (0.3 + 0.3 * spot.w) * 0.9;
    place = mix(from + scatter, place, leaving * leaving);
    place = mix(place, to + scatter, arriving * (2.0 - arriving));
    size *= 1.45;
    vTint = mix(tintAt(distance), inkColor.rgb, onLightGround() ? 0.3 : 0.45);
    vStrength = step(0.0, way) * step(way, 1.0) * 0.9
        * smoothstep(0.0, 0.03, way) * ramp(1.0, 0.965, way);
#else
    float speed = (spot.w > 0.35 ? 1.0 : -1.0) * (0.25 + 0.5 * spot.w) * (1.0 + inside * 1.2);
    float distance = mod(spot.x * tube.x + screen.w * speed, tube.x);
    Ring ring = ringAt(distance);
    place = ring.place + around(ring, spot.y + distance * 0.3) * radiusAt(distance) * spot.z;
    float ahead = distance - journey.y;
    vTint = mix(tintAt(distance), inkColor.rgb, onLightGround() ? 0.18 : 0.25);
    vStrength = mix(onLightGround() ? 0.78 : 0.62, smoothstep(0.35, 1.1, ahead) * ramp(11.0, 4.0, ahead) * 0.95, inside)
        * smoothstep(0.0, 0.02, distance / tube.x) * ramp(1.0, 0.98, distance / tube.x);
    size *= mix(1.0, 0.55, inside);
#endif
    float density = mix(inkColor.w, 1.0, inside);
    vStrength *= remoteColor.w * step(fract(spot.w * 7.3), density);
    size *= mix(1.55, 1.0, density);
    place += (cameraRight.xyz * corner.x + cameraUp.xyz * corner.y * 0.8) * size;
    gl_Position = viewProjection * vec4(place, 1.0);
}
)glsl";

        constexpr char const* byteFragment = R"glsl(
in vec2 vCorner;
in float vStrength;
in vec3 vTint;
flat in vec2 vDigits;
uniform sampler2D digits;
out vec4 color;

void main() {
    if (vStrength < 0.01) discard;
    float digit = vCorner.x < 0.5 ? vDigits.x : vDigits.y;
    vec2 place = vec2((digit + 0.08 + 0.84 * fract(vCorner.x * 2.0)) / 16.0, vCorner.y);
    // The gradients are the ones of the whole byte, a jump between its digits would pick a blurred size.
    vec2 stride = vec2(0.84 * 2.0 / 16.0, 1.0);
    float ink = textureGrad(digits, place, dFdx(vCorner) * stride, dFdy(vCorner) * stride).r;
    color = glaze(vTint, ink * vStrength * unveiled());
}
)glsl";

        constexpr char const* glowVertex = R"glsl(
void main() {
    vec2 corner = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(corner, 0.0, 1.0);
}
)glsl";

        constexpr char const* glowFragment = R"glsl(
out vec4 color;

float noise(vec2 place) { return fract(sin(dot(place, vec2(12.9898, 78.233))) * 43758.5453); }

void main() {
    vec2 place = gl_FragCoord.xy / screen.xy * 2.0 - 1.0 - glow.xy;
    float reach = length(place * vec2(screen.x / screen.y, 1.0)) / (2.0 * glow.z);
    float strength = glow.w * exp(-reach * reach * 3.0);
    // Without the noise a gradient this wide shows its steps.
    strength += (noise(gl_FragCoord.xy) - 0.5) / 160.0 * smoothstep(0.0, 0.04, strength);
    color = glaze(mix(remoteColor.rgb, vec3(1.0), onLightGround() ? 0.3 : 0.12), max(strength, 0.0));
}
)glsl";
    }

    Sources glass()
    {
        return {
            .vertex = vertexStart() + glassVertex,
            .fragment = fragmentStart() + glassFragment,
        };
    }

    Sources fibres()
    {
        return {
            .vertex = vertexStart() + fibreVertex,
            .fragment = fragmentStart() + fibreFragment,
        };
    }

    Sources bytes(bool isBurst)
    {
        return {
            .vertex = vertexStart(isBurst ? "#define BURST\n" : "") + byteVertex,
            .fragment = fragmentStart() + byteFragment,
        };
    }

    Sources glow()
    {
        return {
            .vertex = vertexStart() + glowVertex,
            .fragment = fragmentStart() + glowFragment,
        };
    }
}
