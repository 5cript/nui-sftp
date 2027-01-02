#include <frontend/tube/scene.hpp>

#include <frontend/tube/glyph_atlas.hpp>
#include <frontend/tube/graphics.hpp>
#include <frontend/tube/shaders.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

namespace NuiSftpPage::Tube
{
    namespace
    {
        constexpr float fullTurn = 2.0f * std::numbers::pi_v<float>;
        constexpr int ringSegments = 64;
        constexpr int shellRings = 260;
        constexpr int fibreSegments = 200;
        constexpr GLsizei fibreCount = 130;
        constexpr GLsizei byteCount = 520;
        constexpr GLsizei bytesPerBurst = 140;

        using Vector4 = std::array<float, 4u>;

        Vector4 withFourth(Vector3 const& vector, float fourth = 0.0f)
        {
            return {vector.x, vector.y, vector.z, fourth};
        }

        /**
         * @brief The uniform block of the shaders, std140. Only full vectors, so nothing needs padding.
         */
        struct SceneBlock
        {
            Matrix4 viewProjection{};
            Vector4 cameraRight{};
            Vector4 cameraUp{};
            Vector4 cameraPlace{};
            Vector4 pathRight{};
            Vector4 pathUp{};
            Vector4 pathBack{};
            Vector4 pathCenter{};
            Vector4 pathShape{};
            Vector4 tube{};
            Vector4 localColor{};
            Vector4 remoteColor{};
            Vector4 inkColor{};
            Vector4 screen{};
            Vector4 journey{};
            Vector4 glow{};
            Vector4 veil{};
            Vector4 burstHeads{};
            Vector4 burstDirections{};
            std::array<Vector4, burstCount> burstFrom{};
            std::array<Vector4, burstCount> burstTo{};
        };

        /**
         * @brief Local, remote and the brightest or darkest tone, as sRGB. The same hues as in tokens.css.
         */
        struct Palette
        {
            Vector3 local;
            Vector3 remote;
            Vector3 ink;
        };
        constexpr Palette darkPalette{
            .local = {0.663f, 0.545f, 1.0f},
            .remote = {0.247f, 0.839f, 0.847f},
            .ink = {1.0f, 1.0f, 1.0f},
        };
        constexpr Palette lightPalette{
            .local = {0.455f, 0.235f, 0.875f},
            .remote = {0.0f, 0.565f, 0.600f},
            .ink = {0.078f, 0.086f, 0.169f},
        };

        struct RingVertex
        {
            float part;
            float along;
            float radius;
            float angle;
            float outward;
            float forward;
        };

        struct OutlinePoint
        {
            float along;
            float radius;
        };

        /**
         * @brief Half of the cut through an arrowhead, in radii of the tube: the flat side, a round rim and the tip.
         */
        std::vector<OutlinePoint> arrowheadOutline()
        {
            constexpr float rimRound = 0.13f;
            constexpr float rimRadius = 2.02f;
            constexpr float tipRound = 0.1f;
            constexpr float tipAt = 2.72f;
            constexpr int roundSteps = 8;
            constexpr int straightSteps = 6;

            auto const slant = std::atan2(tipAt, rimRadius);
            std::vector<OutlinePoint> outline;
            for (int step = 0; step <= straightSteps; ++step)
                outline.push_back({0.0f, mix(1.0f, rimRadius, static_cast<float>(step) / straightSteps)});
            // From straight down to square to the slanted side.
            auto const rimTurn = std::numbers::pi_v<float> - slant;
            for (int step = 1; step <= roundSteps; ++step)
            {
                auto const angle = rimTurn * static_cast<float>(step) / roundSteps;
                outline.push_back({rimRound * (1.0f - std::cos(angle)), rimRadius + rimRound * std::sin(angle)});
            }
            auto const sideStart = outline.back();
            auto const tipStart = OutlinePoint{tipAt - tipRound * std::cos(slant) * 0.4f, tipRound};
            for (int step = 1; step <= straightSteps; ++step)
            {
                auto const amount = static_cast<float>(step) / straightSteps;
                outline.push_back(
                    {mix(sideStart.along, tipStart.along, amount), mix(sideStart.radius, tipStart.radius, amount)}
                );
            }
            outline.push_back({tipAt + 0.02f, tipRound * 0.5f});
            outline.push_back({tipAt + 0.03f, 0.0f});
            return outline;
        }

        struct Mesh
        {
            std::vector<RingVertex> vertices;
            std::vector<std::uint32_t> indices;

            void addRing(RingVertex vertex, bool isFirst)
            {
                constexpr auto perRing = static_cast<std::uint32_t>(ringSegments + 1);
                auto const start = static_cast<std::uint32_t>(vertices.size());
                for (int segment = 0; segment <= ringSegments; ++segment)
                {
                    vertex.angle = fullTurn * static_cast<float>(segment) / ringSegments;
                    vertices.push_back(vertex);
                }
                if (isFirst)
                    return;
                for (auto here = start; here + 1u < start + perRing; ++here)
                {
                    auto const before = here - perRing;
                    for (auto const index : {before, here, before + 1u, here, here + 1u, before + 1u})
                        indices.push_back(index);
                }
            }

            void addArrowhead(float part)
            {
                auto const outline = arrowheadOutline();
                for (std::size_t index = 0u; index < outline.size(); ++index)
                {
                    auto const& before = outline[index == 0u ? 0u : index - 1u];
                    auto const& after = outline[index + 1u == outline.size() ? index : index + 1u];
                    auto const along = after.along - before.along;
                    auto const radius = after.radius - before.radius;
                    auto const length = std::hypot(along, radius);
                    addRing(
                        {
                            .part = part,
                            .along = outline[index].along,
                            .radius = outline[index].radius,
                            .angle = 0.0f,
                            .outward = along / length,
                            .forward = -radius / length,
                        },
                        index == 0u
                    );
                }
            }
        };

        Mesh tubeMesh()
        {
            Mesh mesh;
            for (int ring = 0; ring <= shellRings; ++ring)
            {
                mesh.addRing(
                    {
                        .part = 0.0f,
                        .along = static_cast<float>(ring) / shellRings,
                        .radius = 1.0f,
                        .angle = 0.0f,
                        .outward = 1.0f,
                        .forward = 0.0f,
                    },
                    ring == 0
                );
            }
            mesh.addArrowhead(1.0f);
            mesh.addArrowhead(2.0f);
            return mesh;
        }

        /**
         * @brief The same numbers on every visit, so that the tube has a composed look.
         */
        class Scatter
        {
          public:
            float operator()()
            {
                return static_cast<float>(engine_()) / static_cast<float>(std::minstd_rand::max());
            }

          private:
            std::minstd_rand engine_{7u};
        };

        std::vector<float> fibreData(Scatter& scatter)
        {
            std::vector<float> data;
            for (int index = 0; index < fibreCount; ++index)
            {
                auto const isReturning = index % 3 == 0;
                data.insert(
                    data.end(),
                    {
                        scatter() * fullTurn,
                        std::sqrt(scatter()) * 0.84f,
                        scatter(),
                        (0.5f + scatter()) * (isReturning ? -1.0f : 1.0f),
                    }
                );
            }
            return data;
        }

        std::vector<float> byteData(Scatter& scatter, int count, int perBurst)
        {
            // A zip file starts with these.
            constexpr std::array<float, 4u> zipStart{0x50, 0x4b, 0x03, 0x04};
            std::vector<float> data;
            for (int index = 0; index < count; ++index)
            {
                auto const inBurst = perBurst > 0 ? index % perBurst : static_cast<int>(zipStart.size());
                auto const isStart = inBurst < static_cast<int>(zipStart.size());
                auto const value = std::floor(scatter() * 255.99f);
                data.insert(
                    data.end(),
                    {
                        scatter(),
                        scatter() * fullTurn,
                        std::sqrt(scatter()) * 0.8f,
                        scatter(),
                        isStart ? zipStart[static_cast<std::size_t>(inBurst)] : value,
                        perBurst > 0 ? static_cast<float>(index / perBurst) : 0.0f,
                    }
                );
            }
            return data;
        }

        template <typename Element>
        Buffer filledBuffer(GLenum target, std::vector<Element> const& data)
        {
            auto buffer = makeBuffer();
            glBindBuffer(target, buffer.name());
            glBufferData(target, static_cast<GLsizeiptr>(data.size() * sizeof(Element)), data.data(), GL_STATIC_DRAW);
            return buffer;
        }

        void floatAttribute(GLuint location, GLint size, GLsizei floatsPerElement, std::size_t offset, GLuint divisor)
        {
            glEnableVertexAttribArray(location);
            glVertexAttribPointer(
                location,
                size,
                GL_FLOAT,
                GL_FALSE,
                floatsPerElement * static_cast<GLsizei>(sizeof(float)),
                reinterpret_cast<void const*>(offset * sizeof(float))
            );
            glVertexAttribDivisor(location, divisor);
        }

        struct Shell
        {
            VertexArray array = makeVertexArray();
            Buffer vertices;
            Buffer indices;
            GLsizei indexCount = 0;

            Shell()
            {
                auto const mesh = tubeMesh();
                glBindVertexArray(array.name());
                vertices = filledBuffer(GL_ARRAY_BUFFER, mesh.vertices);
                indices = filledBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.indices);
                indexCount = static_cast<GLsizei>(mesh.indices.size());
                floatAttribute(0u, 4, 6, 0u, 0u);
                floatAttribute(1u, 2, 6, 4u, 0u);
            }

            void draw() const
            {
                glBindVertexArray(array.name());
                glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr);
            }
        };

        /**
         * @brief One shape, drawn many times with other numbers.
         */
        struct Swarm
        {
            VertexArray array = makeVertexArray();
            Buffer corners;
            Buffer elements;
            GLsizei cornerCount = 0;
            GLsizei count = 0;

            void draw(float share) const
            {
                glBindVertexArray(array.name());
                glDrawArraysInstanced(
                    GL_TRIANGLE_STRIP, 0, cornerCount, static_cast<GLsizei>(static_cast<float>(count) * share)
                );
            }
        };

        Swarm fibreSwarm(Scatter& scatter)
        {
            std::vector<float> ribbon;
            for (int segment = 0; segment <= fibreSegments; ++segment)
            {
                auto const along = static_cast<float>(segment) / fibreSegments;
                ribbon.insert(ribbon.end(), {along, -1.0f, along, 1.0f});
            }
            Swarm swarm;
            glBindVertexArray(swarm.array.name());
            swarm.corners = filledBuffer(GL_ARRAY_BUFFER, ribbon);
            floatAttribute(0u, 2, 2, 0u, 0u);
            swarm.elements = filledBuffer(GL_ARRAY_BUFFER, fibreData(scatter));
            floatAttribute(1u, 4, 4, 0u, 1u);
            swarm.cornerCount = 2 * (fibreSegments + 1);
            swarm.count = fibreCount;
            return swarm;
        }

        Swarm byteSwarm(std::vector<float> const& data)
        {
            constexpr GLsizei floatsPerByte = 6;
            Swarm swarm;
            glBindVertexArray(swarm.array.name());
            swarm.corners =
                filledBuffer(GL_ARRAY_BUFFER, std::vector<float>{-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f});
            floatAttribute(0u, 2, 2, 0u, 0u);
            swarm.elements = filledBuffer(GL_ARRAY_BUFFER, data);
            floatAttribute(1u, 4, floatsPerByte, 0u, 1u);
            floatAttribute(2u, 2, floatsPerByte, 4u, 1u);
            swarm.cornerCount = 4;
            swarm.count = static_cast<GLsizei>(data.size()) / floatsPerByte;
            return swarm;
        }

        SceneBlock blockOf(SceneState const& state, Scene::Target const& target)
        {
            constexpr float nearPlane = 0.02f;
            constexpr float farPlane = 120.0f;
            auto const& [path, camera] = std::tie(state.path, state.camera);
            auto const& palette = target.isDark ? darkPalette : lightPalette;
            auto const width = static_cast<float>(target.width);
            auto const height = static_cast<float>(target.height);

            SceneBlock block{
                .viewProjection = perspective(camera.fieldOfView, width / height, nearPlane, farPlane) *
                    viewMatrix(camera.position, camera.orientation),
                .cameraRight = withFourth(camera.orientation.right),
                .cameraUp = withFourth(camera.orientation.up),
                .cameraPlace = withFourth(camera.position),
                .pathRight = withFourth(path.orientation.right),
                .pathUp = withFourth(path.orientation.up),
                .pathBack = withFourth(path.orientation.back),
                .pathCenter = withFourth(path.center, path.wave),
                .pathShape = {path.halfWidth, path.bottom, path.top, path.bendRadius},
                .tube = {path.length(), state.tubeRadius, state.flare, state.headStrength},
                .localColor = withFourth(palette.local, target.isDark ? 0.0f : 1.0f),
                .remoteColor = withFourth(palette.remote, state.visibility),
                .inkColor = withFourth(palette.ink, state.density),
                .screen = {width, height, target.pixelRatio, state.time},
                .journey = {state.inside, state.cameraDistance, state.flow, 0.0f},
                .glow = {state.glow.x, state.glow.y, state.glow.radius, state.glow.strength},
                .veil = {state.veil, state.veilHeight, 0.0f, 0.0f},
            };
            for (std::size_t index = 0u; index < burstCount; ++index)
            {
                auto const& burst = state.bursts[index];
                block.burstHeads[index] = burst.head;
                block.burstDirections[index] = burst.isUpload ? 1.0f : -1.0f;
                block.burstFrom[index] = withFourth(burst.from);
                block.burstTo[index] = withFourth(burst.to);
            }
            return block;
        }

        bool isAnyOnTheWay(SceneState const& state)
        {
            for (auto const& burst : state.bursts)
            {
                if (burst.head > 0.0f)
                    return true;
            }
            return false;
        }
    }

    struct Scene::Implementation
    {
        Program glassProgram;
        Program fibreProgram;
        Program byteProgram;
        Program burstProgram;
        Program glowProgram;
        Scatter scatter{};
        Shell shell{};
        Swarm fibres{fibreSwarm(scatter)};
        Swarm bytes{byteSwarm(byteData(scatter, byteCount, 0))};
        Swarm bursts{
            byteSwarm(byteData(scatter, static_cast<int>(burstCount) * bytesPerBurst, bytesPerBurst)),
        };
        VertexArray nothing{makeVertexArray()};
        Buffer block{makeBuffer()};
        GlyphAtlas glyphs{};
        GLint shellUniform{glGetUniformLocation(glassProgram.name(), "shell")};
        GLint layerUniform{glGetUniformLocation(glassProgram.name(), "layer")};

        // Around the tube: its shadow on a light ground, or its shine on a dark one.
        void drawSurroundings(bool isDark) const
        {
            glUseProgram(glassProgram.name());
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glUniform1f(layerUniform, 2.0f);
            if (isDark)
                glUniform4f(shellUniform, 0.0f, 0.0f, 0.0f, 2.3f);
            else
                glUniform4f(shellUniform, 0.1f, -0.3f, -0.4f, 1.45f);
            shell.draw();
            glDisable(GL_CULL_FACE);
        }

        void drawGlass(bool isNearSide) const
        {
            glUseProgram(glassProgram.name());
            glEnable(GL_CULL_FACE);
            glCullFace(isNearSide ? GL_BACK : GL_FRONT);
            glUniform1f(layerUniform, isNearSide ? 1.0f : 0.0f);
            glUniform4f(shellUniform, 0.0f, 0.0f, 0.0f, 1.0f);
            shell.draw();
            glDisable(GL_CULL_FACE);
        }
    };

    Scene::Scene(std::unique_ptr<Implementation> implementation)
        : impl_{std::move(implementation)}
    {}
    Scene::~Scene() = default;

    std::unique_ptr<Scene> Scene::create()
    {
        auto const make = [](Shaders::Sources const& sources)
        {
            return makeProgram(sources.vertex, sources.fragment);
        };
        auto glass = make(Shaders::glass());
        auto fibres = make(Shaders::fibres());
        auto bytes = make(Shaders::bytes(false));
        auto bursts = make(Shaders::bytes(true));
        auto glow = make(Shaders::glow());
        if (!glass || !fibres || !bytes || !bursts || !glow)
            return nullptr;
        return std::unique_ptr<Scene>{new Scene{std::make_unique<Implementation>(
            *std::move(glass), *std::move(fibres), *std::move(bytes), *std::move(bursts), *std::move(glow)
        )}};
    }

    void Scene::draw(SceneState const& state, Target const& target)
    {
        auto const block = blockOf(state, target);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0u, impl_->block.name());
        glBufferData(GL_UNIFORM_BUFFER, sizeof(block), &block, GL_DYNAMIC_DRAW);

        glViewport(0, 0, target.width, target.height);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        if (state.glow.strength > 0.0f)
        {
            glUseProgram(impl_->glowProgram.name());
            glBindVertexArray(impl_->nothing.name());
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        if (state.visibility <= 0.0f)
            return;

        auto const isOutside = state.inside < 1.0f;
        if (isOutside)
            impl_->drawSurroundings(target.isDark);
        impl_->drawGlass(false);

        glUseProgram(impl_->fibreProgram.name());
        impl_->fibres.draw(target.effort);

        impl_->glyphs.bind();
        glUseProgram(impl_->byteProgram.name());
        impl_->bytes.draw(target.effort);

        impl_->drawGlass(true);

        if (isAnyOnTheWay(state))
        {
            glUseProgram(impl_->burstProgram.name());
            impl_->bursts.draw(1.0f);
        }
    }

    void Scene::redrawGlyphs()
    {
        impl_->glyphs.redraw();
    }
}
