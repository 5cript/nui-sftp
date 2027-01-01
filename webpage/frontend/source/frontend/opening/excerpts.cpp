#include <frontend/opening/excerpts.hpp>

#include <frontend/opening/explorer_excerpt.hpp>
#include <frontend/opening/queue_excerpt.hpp>
#include <frontend/opening/snippets_excerpt.hpp>
#include <frontend/opening/terminal_excerpt.hpp>

#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

namespace NuiSftpPage::Opening
{
    namespace
    {
        struct Extent
        {
            float width;
            float height;
        };

        /**
         * @brief How a part of the app is laid out. All sizes are the ones in the app, which is scaled as a whole.
         */
        struct Layout
        {
            /**
             * @brief The last part of the class name.
             */
            std::string name;
            /**
             * @brief For a screen reader.
             */
            std::string label;
            /**
             * @brief It is larger than that only by its scale.
             */
            Extent largest;
            /**
             * @brief Where less room is left, it is scaled down.
             */
            Extent smallest;
            /**
             * @brief Where it is beside the middle, -1 to 1 for as far as the room allows.
             */
            float side;
            /**
             * @brief The smallest scale at which the normal text of this part of the app is 11 pixels high.
             */
            float legibleScale;
        };

        constexpr std::size_t excerptCount = 4u;

        std::array<Layout, excerptCount> const& layouts()
        {
            static std::array<Layout, excerptCount> const list{{
                {
                    .name = "terminal",
                    .label = "Terminal of the app",
                    .largest = {758.0f, 415.0f},
                    .smallest = {424.0f, 220.0f},
                    .side = -0.7f,
                    .legibleScale = 0.85f,
                },
                {
                    .name = "explorer",
                    .label = "File explorer of the app",
                    .largest = {1134.0f, 512.0f},
                    .smallest = {374.0f, 340.0f},
                    .side = 0.7f,
                    .legibleScale = 0.85f,
                },
                {
                    .name = "queue",
                    .label = "Operation queue of the app",
                    .largest = {758.0f, 318.0f},
                    .smallest = {374.0f, 292.0f},
                    .side = -0.7f,
                    .legibleScale = 0.92f,
                },
                {
                    .name = "snippets",
                    .label = "Command snippets of the app",
                    .largest = {860.0f, 530.0f},
                    .smallest = {374.0f, 340.0f},
                    .side = 0.7f,
                    .legibleScale = 0.9f,
                },
            }};
            return list;
        }

        // The distances at which an excerpt appears and is gone. At 1 it stays, in its full size.
        constexpr float farthest = 7.0f;
        constexpr float nearest = 0.3f;

        // The parts of its time. The next excerpt appears while the one before it leaves.
        constexpr float comesFrom = -0.04f;
        constexpr float staysFrom = 0.2f;
        constexpr float leavesFrom = 0.8f;
        constexpr float isGoneAt = 1.03f;

        /**
         * @brief An excerpt at one moment.
         */
        struct Pose
        {
            float distance;
            float opacity;
            /**
             * @brief 0 until it leaves, 1 when it is gone.
             */
            float leaving;

            bool isStaying() const
            {
                return distance == 1.0f;
            }
        };

        Pose poseAt(float time)
        {
            if (time < staysFrom)
            {
                auto const coming = Tube::span(comesFrom, staysFrom, time);
                auto const left = 1.0f - coming;
                return {
                    .distance = Tube::mix(1.0f, farthest, left * left * left),
                    .opacity = Tube::span(0.0f, 0.3f, coming),
                    .leaving = 0.0f,
                };
            }
            if (time < leavesFrom)
                return {.distance = 1.0f, .opacity = 1.0f, .leaving = 0.0f};
            auto const leaving = Tube::span(leavesFrom, isGoneAt, time);
            auto const faster = leaving * leaving;
            return {
                .distance = Tube::mix(1.0f, nearest, faster),
                .opacity = 1.0f - Tube::smooth(0.1f, 0.75f, leaving),
                .leaving = faster,
            };
        }

        /**
         * @brief Where an excerpt stays, and how large it is there.
         */
        struct Stand
        {
            float x = 0.0f;
            float y = 0.0f;
            float scale = 1.0f;
            Extent extent{1.0f, 1.0f};
        };

        constexpr float largestScale = 1.45f;

        // A panel takes the room it gets, as in a smaller window of the app, before it gets smaller itself.
        Stand fitPanel(Layout const& layout, ExcerptRoom const& room)
        {
            auto scale =
                std::min({largestScale, room.width / layout.largest.width, room.height / layout.largest.height});
            if (scale < 1.0f)
            {
                auto const needed = std::min(room.width / layout.smallest.width, room.height / layout.smallest.height);
                scale = std::min(1.0f, std::max(layout.legibleScale, needed));
            }
            return {
                .scale = scale,
                .extent = {
                    .width = std::floor(std::min(layout.largest.width, room.width / scale)),
                    .height = std::floor(std::min(layout.largest.height, room.height / scale)),
                },
            };
        }

        void resize(Nui::val const& element, Extent const& extent)
        {
            auto style = element["style"];
            style.set("width", fmt::format("{}px", extent.width));
            style.set("height", fmt::format("{}px", extent.height));
        }
    }

    struct Excerpts::Implementation
    {
        struct Item
        {
            std::unique_ptr<AppExcerpt> content;
            Nui::val element{Nui::val::undefined()};
            Stand stand{};
            bool isShown = false;
            /**
             * @brief Whether it stays in front of the viewer, where it answers to clicks.
             */
            bool isInFront = false;
            /**
             * @brief The first picture of an excerpt takes the graphics card long enough to stop the scrolling for a
             * moment. It is drawn unseen for so many frames before the ride.
             */
            unsigned framesToPrepare = 12u;
        };

        std::array<Item, excerptCount> items{{
            {.content = std::make_unique<TerminalExcerpt>()},
            {.content = std::make_unique<ExplorerExcerpt>()},
            {.content = std::make_unique<QueueExcerpt>()},
            {.content = std::make_unique<SnippetsExcerpt>()},
        }};

        static void hide(Item& item)
        {
            bringToFront(item, false);
            if (!item.isShown)
                return;
            item.isShown = false;
            item.element["style"].set("visibility", std::string{"hidden"});
        }

        static void bringToFront(Item& item, bool isInFront)
        {
            if (item.isInFront == isInFront)
                return;
            item.isInFront = isInFront;
            item.element.set("inert", !isInFront);
            item.element["classList"].call<void>("toggle", std::string{"app-excerpt--running"}, isInFront);
            item.content->setRunning(isInFront);
        }

        static void show(Item& item, std::string const& transform, float opacity)
        {
            auto style = item.element["style"];
            if (!item.isShown)
            {
                item.isShown = true;
                style.set("visibility", std::string{"visible"});
            }
            style.set("opacity", fmt::format("{:.3f}", opacity));
            style.set("transform", transform);
        }

        Nui::ElementRenderer element(std::size_t index, bool isFlying)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            auto const& layout = layouts()[index];
            auto& item = items[index];
            return div{
                class_ = fmt::format(
                    "app-look app-excerpt app-excerpt--{}{}", layout.name, isFlying ? " ride__excerpt" : ""
                ),
                role = "group",
                "aria-label"_attr = layout.label,
                "inert"_attr = isFlying,
                reference.onMaterialize(
                    [&item](Nui::val element)
                    {
                        item.element = element;
                        item.isShown = false;
                        if (item.isInFront)
                            item.content->setRunning(false);
                        item.isInFront = false;
                    }
                ),
            }((*item.content)());
        }
    };

    Excerpts::Excerpts()
        : impl_{std::make_unique<Implementation>()}
    {}
    Excerpts::~Excerpts() = default;

    Nui::ElementRenderer Excerpts::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        return div{
            class_ = "ride__excerpts",
        }(Nui::range(layouts()),
            [impl = impl_.get()](long long index, Layout const&) -> Nui::ElementRenderer
            {
                return impl->element(static_cast<std::size_t>(index), true);
            });
    }

    Nui::ElementRenderer Excerpts::still(std::size_t index)
    {
        return impl_->element(index, false);
    }

    std::size_t Excerpts::count()
    {
        return excerptCount;
    }

    void Excerpts::setRoom(ExcerptRoom const& room)
    {
        for (std::size_t index = 0u; index < layouts().size(); ++index)
        {
            auto const& layout = layouts()[index];
            auto& item = impl_->items[index];
            auto stand = fitPanel(layout, room);
            auto const free = std::max(0.0f, room.width - stand.extent.width * stand.scale);
            stand.x = room.left + (room.width + free * layout.side) / 2.0f;
            stand.y = room.top + room.height / 2.0f;
            item.stand = stand;
            resize(item.element, stand.extent);
        }
    }

    void Excerpts::place(
        Moment const& moment,
        Tube::Ride const& ride,
        Tube::SceneState const& state,
        Tube::ViewSize const& view,
        float shift
    )
    {
        // They come out of the distance of the tube, which winds.
        constexpr float ahead = 6.0f;
        auto const distance = ride.sight(state, state.cameraDistance + ahead, 0.0f, 0.0f);
        auto const originX =
            std::clamp(distance ? distance->x : view.width / 2.0f, view.width * 0.3f, view.width * 0.7f);
        auto const originY =
            std::clamp(distance ? distance->y : view.height / 2.0f, view.height * 0.35f, view.height * 0.6f) + shift;

        for (std::size_t index = 0u; index < layouts().size(); ++index)
        {
            auto& item = impl_->items[index];
            auto const time = moment.passed - static_cast<float>(index);
            auto pose = poseAt(time);
            auto opacity = pose.opacity * moment.opacity;
            if (time <= comesFrom || time >= isGoneAt || opacity <= 0.0f)
            {
                if (item.framesToPrepare == 0u)
                {
                    Implementation::hide(item);
                    continue;
                }
                --item.framesToPrepare;
                // Less than one step of a colour.
                constexpr float unseen = 0.003f;
                pose = {.distance = farthest, .opacity = unseen, .leaving = 0.0f};
                opacity = unseen;
            }
            auto const side = layouts()[index].side > 0.0f ? 1.0f : -1.0f;
            auto const& stand = item.stand;
            Implementation::bringToFront(item, pose.isStaying() && opacity >= 1.0f);
            if (pose.isStaying())
            {
                // On whole pixels, the text is sharper there. In three dimensions like before: it stays a layer of its
                // own.
                auto const left = std::round(stand.x - stand.extent.width * stand.scale / 2.0f);
                auto const top = std::round(stand.y - stand.extent.height * stand.scale / 2.0f);
                Implementation::show(
                    item, fmt::format("translate3d({:.0f}px,{:.0f}px,0) scale({:.4f})", left, top, stand.scale), opacity
                );
                continue;
            }
            // It faces the middle of the tube until it is near.
            auto const turn = side * -9.0f * (Tube::span(1.0f, 4.0f, pose.distance) + pose.leaving * 3.0f);
            auto const aside = side * view.width * 0.6f * pose.leaving;
            auto const scale = stand.scale / pose.distance;
            auto const x = originX + (stand.x - originX) / pose.distance + aside;
            auto const y = originY + (stand.y - originY) / pose.distance;
            Implementation::show(
                item,
                fmt::format(
                    "translate3d({:.1f}px,{:.1f}px,0) scale({:.4f}) perspective(1600px) translate({:.1f}px,{:.1f}px) "
                    "rotateY({:.2f}deg) translate({:.1f}px,{:.1f}px)",
                    x - stand.extent.width * scale / 2.0f,
                    y - stand.extent.height * scale / 2.0f,
                    scale,
                    stand.extent.width / 2.0f,
                    stand.extent.height / 2.0f,
                    turn,
                    -stand.extent.width / 2.0f,
                    -stand.extent.height / 2.0f
                ),
                opacity
            );
        }
    }
}
