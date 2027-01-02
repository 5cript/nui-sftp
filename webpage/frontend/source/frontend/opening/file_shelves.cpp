#include <frontend/opening/file_shelves.hpp>

#include <frontend/browser.hpp>
#include <frontend/opening/app_parts.hpp>
#include <frontend/opening/file_icon.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NuiSftpPage::Opening
{
    namespace
    {
        using namespace std::chrono_literals;

        enum class TileState
        {
            Resting,
            /**
             * @brief On its way to the other side.
             */
            Selected,
            /**
             * @brief Not complete yet.
             */
            Arriving
        };

        struct Tile
        {
            FileEntry entry;
            Side side;
            bool isCopy = false;
            Nui::Observed<TileState> state{TileState::Resting};
            Nui::val element = Nui::val::undefined();
        };
        using SharedTile = std::shared_ptr<Tile>;
        using Tiles = Nui::Observed<std::vector<SharedTile>>;

        constexpr std::size_t fullCapacity = 6u;
        constexpr std::size_t smallCapacity = 4u;

        // The sizes are bytes, the app counts in steps of 1024.
        std::vector<FileEntry> firstFiles(Side side, std::size_t capacity)
        {
            FileEntry const blog{.name = "blog", .size = 48200, .kind = FileKind::Folder, .fileCount = 12};
            FileEntry const images{.name = "images", .size = 31876710, .kind = FileKind::Folder, .fileCount = 24};
            FileEntry const indexPage{.name = "index.html", .size = 1563, .kind = FileKind::Page};
            FileEntry const aboutPage{.name = "about.html", .size = 3250, .kind = FileKind::Page};
            FileEntry const photos{.name = "photos.zip", .size = 90596966};
            FileEntry const tour{.name = "tour.mp4", .size = 212480512};
            FileEntry const backups{.name = "backups", .size = 6291456000, .kind = FileKind::Folder, .fileCount = 31};
            FileEntry const users{.name = "users.sql", .size = 188723};

            if (side == Side::Remote)
            {
                if (capacity < smallCapacity)
                    return {users};
                return {backups, users};
            }
            if (capacity < smallCapacity)
                return {indexPage, photos};
            if (capacity < fullCapacity)
                return {blog, indexPage, photos, tour};
            return {blog, images, aboutPage, indexPage, photos, tour};
        }

        std::string tileClass(TileState state)
        {
            switch (state)
            {
                case TileState::Selected:
                    return "file-tile file-tile--selected";
                case TileState::Arriving:
                    return "file-tile file-tile--arriving";
                case TileState::Resting:
                    break;
            }
            return "file-tile";
        }

        /**
         * @brief A tile under a pressed pointer. It is only dragged once the pointer has moved a little.
         */
        struct Drag
        {
            SharedTile tile;
            int pointer;
            double startX;
            double startY;
            double lastX;
            double tilt = 0.0;
            Nui::val ghost = Nui::val::undefined();

            bool isMoving() const
            {
                return !ghost.isUndefined();
            }
        };
    }

    struct FileShelves::Implementation
    {
        std::function<bool()> canSend;
        std::function<void(Shipment)> onSend;
        std::size_t capacity = fullCapacity;
        std::array<Tiles, 2u> tiles{};
        std::array<Nui::Observed<bool>, 2u> isDropTarget{};
        std::array<Nui::val, 2u> shelves{Nui::val::undefined(), Nui::val::undefined()};
        std::optional<Drag> drag{};
        bool isTouched = false;
        bool isClickOfDrag = false;
        Browser::EventListener moveListener{
            Nui::val::global("window"),
            "pointermove",
            [this](Nui::val event)
            {
                if (drag)
                    moveDrag(event);
            },
        };
        Browser::EventListener upListener{
            Nui::val::global("window"),
            "pointerup",
            [this](Nui::val event)
            {
                if (drag)
                    endDrag(event, true);
                else if (isClickOfDrag)
                    allowClicksAgain();
            },
        };
        Browser::EventListener cancelListener{
            Nui::val::global("window"),
            "pointercancel",
            [this](Nui::val event)
            {
                if (drag)
                    endDrag(event, false);
            },
        };

        Implementation(std::function<bool()> canSendFile, std::function<void(Shipment)> onSendFile)
            : canSend{std::move(canSendFile)}
            , onSend{std::move(onSendFile)}
        {
            fill();
        }

        Tiles& tilesOf(Side side)
        {
            return tiles[static_cast<std::size_t>(side)];
        }

        // The first files, and behind them as many of the newest copies as there is room for.
        void fill()
        {
            for (auto const side : {Side::Local, Side::Remote})
            {
                auto const& current = tilesOf(side).value();
                std::vector<SharedTile> copies;
                std::ranges::copy_if(
                    current,
                    std::back_inserter(copies),
                    [](SharedTile const& tile)
                    {
                        return tile->isCopy;
                    }
                );
                auto const surplus = copies.size() - std::min(copies.size(), capacity - 1u);
                copies.erase(copies.begin(), copies.begin() + static_cast<std::ptrdiff_t>(surplus));

                std::vector<SharedTile> next;
                for (auto const& entry : firstFiles(side, capacity))
                {
                    auto const isSame = [&entry](SharedTile const& tile)
                    {
                        return tile->entry.name == entry.name;
                    };
                    if (std::ranges::any_of(copies, isSame))
                        continue;
                    auto const known = std::ranges::find_if(current, isSame);
                    next.push_back(
                        known == current.end() ? std::make_shared<Tile>(Tile{.entry = entry, .side = side}) : *known
                    );
                }
                while (next.size() + copies.size() > capacity)
                    next.erase(next.begin());
                next.insert(next.end(), copies.begin(), copies.end());
                tilesOf(side) = std::move(next);
            }
        }

        // The tile a new file takes the place of: the same file, or the oldest copy when the side is full.
        void makeRoom(Side side, std::string const& name)
        {
            auto& list = tilesOf(side);
            auto const& current = list.value();
            auto obsolete = std::ranges::find_if(
                current,
                [&name](SharedTile const& tile)
                {
                    return tile->entry.name == name;
                }
            );
            if (obsolete == current.end() && current.size() >= capacity)
            {
                obsolete = std::ranges::find_if(
                    current,
                    [](SharedTile const& tile)
                    {
                        return tile->isCopy && tile->state.value() == TileState::Resting;
                    }
                );
                if (obsolete == current.end())
                    obsolete = current.begin();
            }
            if (obsolete != current.end())
                list.erase(list.begin() + (obsolete - current.begin()));
        }

        void send(SharedTile const& tile)
        {
            if (tile->state.value() != TileState::Resting || !canSend())
                return;
            auto const side = opposite(tile->side);
            auto const isOnItsWay = std::ranges::any_of(
                tilesOf(side).value(),
                [&tile](SharedTile const& other)
                {
                    return other->entry.name == tile->entry.name && other->state.value() != TileState::Resting;
                }
            );
            if (isOnItsWay)
                return;

            makeRoom(side, tile->entry.name);
            auto arriving = std::make_shared<Tile>(Tile{.entry = tile->entry, .side = side, .isCopy = true});
            arriving->state = TileState::Arriving;
            tilesOf(side).push_back(arriving);
            tile->state = TileState::Selected;
            // The place of the new tile is needed right away.
            Nui::globalEventContext.executeActiveEventsImmediately();
            auto const elementOf = [](SharedTile const& shared)
            {
                return [shared]()
                {
                    return shared->element;
                };
            };
            onSend({
                .entry = tile->entry,
                .from = tile->side,
                .source = elementOf(tile),
                .target = elementOf(arriving),
            });
        }

        void rest(Side side, std::string const& name)
        {
            for (auto const& tile : tilesOf(side).value())
            {
                if (tile->entry.name == name)
                    tile->state = TileState::Resting;
            }
        }

        void press(SharedTile const& tile, Nui::val const& event)
        {
            constexpr int mainButton = 0;
            if (event["button"].as<int>() != mainButton || tile->state.value() != TileState::Resting)
                return;
            auto const x = event["clientX"].as<double>();
            drag = Drag{
                .tile = tile,
                .pointer = event["pointerId"].as<int>(),
                .startX = x,
                .startY = event["clientY"].as<double>(),
                .lastX = x,
            };
        }

        void liftTile(Nui::val const& event)
        {
            isTouched = true;
            auto const& element = drag->tile->element;
            drag->ghost = element.call<Nui::val>("cloneNode", true);
            drag->ghost.set("className", std::string{"file-tile file-tile--ghost"});
            drag->ghost.call<void>("setAttribute", std::string{"aria-hidden"}, std::string{"true"});
            auto style = drag->ghost["style"];
            style.set("width", fmt::format("{}px", element["offsetWidth"].as<double>()));
            style.set("height", fmt::format("{}px", element["offsetHeight"].as<double>()));
            Nui::val::global("document")["body"].call<void>("append", drag->ghost);
            // The pointer may leave the window while it is pressed.
            element.call<void>("setPointerCapture", event["pointerId"]);
        }

        void moveDrag(Nui::val const& event)
        {
            if (event["pointerId"].as<int>() != drag->pointer)
                return;
            constexpr double liftAfter = 7.0;
            auto const x = event["clientX"].as<double>();
            auto const y = event["clientY"].as<double>();
            if (!drag->isMoving())
            {
                if (std::hypot(x - drag->startX, y - drag->startY) < liftAfter)
                    return;
                liftTile(event);
            }
            constexpr double steepest = 12.0;
            drag->tilt += (std::clamp((x - drag->lastX) * 1.2, -steepest, steepest) - drag->tilt) * 0.25;
            drag->lastX = x;
            drag->ghost["style"].set(
                "transform",
                fmt::format("translate3d({:.1f}px,{:.1f}px,0) translate(-50%,-55%) rotate({:.1f}deg)", x, y, drag->tilt)
            );
            markDropTarget(isBeyondMiddle(x));
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        // Half of the page takes the file, so that no exact aim is needed.
        bool isBeyondMiddle(double x) const
        {
            auto const width = Nui::val::global("innerWidth").as<double>();
            constexpr double clearly = 0.53;
            return drag->tile->side == Side::Local ? x > width * clearly : x < width * (1.0 - clearly);
        }

        void markDropTarget(bool isOver)
        {
            auto const side = drag ? opposite(drag->tile->side) : Side::Local;
            isDropTarget[static_cast<std::size_t>(side)].assignChecked(isOver);
        }

        void endDrag(Nui::val const& event, bool isDrop)
        {
            if (event["pointerId"].as<int>() != drag->pointer)
                return;
            if (drag->isMoving())
            {
                // The browser makes a click of it when the pointer comes back to the tile.
                isClickOfDrag = true;
                allowClicksAgain();
                auto const isSent = isDrop && isBeyondMiddle(event["clientX"].as<double>());
                markDropTarget(false);
                dropGhost(isSent);
                auto const tile = drag->tile;
                drag.reset();
                if (isSent)
                    send(tile);
                Nui::globalEventContext.executeActiveEventsImmediately();
                return;
            }
            drag.reset();
        }

        void allowClicksAgain()
        {
            Browser::callLater(
                50ms,
                [this]()
                {
                    isClickOfDrag = false;
                }
            );
        }

        void cancelDrag()
        {
            if (drag->isMoving())
            {
                // The pointer is still down, its click comes later.
                isClickOfDrag = true;
                markDropTarget(false);
                drag->ghost.call<void>("remove");
            }
            drag.reset();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        void dropGhost(bool isSent)
        {
            auto ghost = drag->ghost;
            auto style = ghost["style"];
            if (isSent)
                style.set("scale", std::string{"0.5"});
            else
            {
                auto const home = Browser::boxOf(drag->tile->element);
                style.set(
                    "transform",
                    fmt::format(
                        "translate3d({:.1f}px,{:.1f}px,0) translate(-50%,-50%)",
                        home.middle(),
                        home.top + home.height / 2.0
                    )
                );
            }
            ghost["classList"].call<void>("add", std::string{"file-tile--dropped"});
            Browser::callLater(
                300ms,
                [ghost]()
                {
                    ghost.call<void>("remove");
                }
            );
        }

        Nui::ElementRenderer tile(SharedTile const& tile)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            return button{
                class_ = Nui::observe(tile->state).generate(tileClass),
                type = "button",
                "aria-label"_attr = fmt::format(
                    "Send {} to the {} side", tile->entry.name, tile->side == Side::Local ? "remote" : "local"
                ),
                reference.onMaterialize(
                    [weakTile = std::weak_ptr{tile}](Nui::val element)
                    {
                        if (auto const shared = weakTile.lock())
                            shared->element = element;
                    }
                ),
                "pointerdown"_event =
                    [this, tile](Nui::val event)
                {
                    press(tile, event);
                },
                // A picture inside of a button would start the drag of the browser.
                "dragstart"_event =
                    [](Nui::val event)
                {
                    event.call<void>("preventDefault");
                },
                onClick =
                    [this, tile]()
                {
                    if (isClickOfDrag)
                        return;
                    isTouched = true;
                    send(tile);
                },
            }(fileIcon(tile->entry.kind), span{class_ = "file-tile__name"}(tile->entry.name));
        }
    };

    FileShelves::FileShelves(std::function<bool()> canSend, std::function<void(Shipment)> onSend)
        : impl_{std::make_unique<Implementation>(std::move(canSend), std::move(onSend))}
    {}
    FileShelves::~FileShelves() = default;

    Nui::ElementRenderer FileShelves::operator()(Side side)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        auto const index = static_cast<std::size_t>(side);
        auto const isLocal = side == Side::Local;
        // clang-format off
        return div{
            class_ = Nui::observe(impl_->isDropTarget[index]).generate(
                [isLocal](bool isTarget) {
                    return fmt::format(
                        "file-shelf file-shelf--{}{}",
                        isLocal ? "local" : "remote",
                        isTarget ? " file-shelf--target" : ""
                    );
                }
            ),
            reference.onMaterialize([impl = impl_.get(), index](Nui::val element) {
                impl->shelves[index] = element;
            })
        }(
            div{
                class_ = "file-shelf__tiles",
                role = "group",
                "aria-label"_attr = isLocal ? "Local files" : "Files on the server"
            }(
                Nui::range(impl_->tilesOf(side)),
                [impl = impl_.get()](long long, SharedTile const& tile) -> Nui::ElementRenderer {
                    return impl->tile(tile);
                }
            ),
            div{class_ = "file-shelf__path-bar app-look"}(AppParts::pathBar(side, span{}(directoryOf(side))))
        );
        // clang-format on
    }

    void FileShelves::setCapacity(std::size_t capacity)
    {
        if (capacity == impl_->capacity)
            return;
        impl_->capacity = capacity;
        impl_->fill();
    }

    void FileShelves::cancelDrag()
    {
        if (impl_->drag)
            impl_->cancelDrag();
    }

    void FileShelves::sendUnasked(std::string const& name)
    {
        if (impl_->isTouched)
            return;
        auto const& local = impl_->tilesOf(Side::Local).value();
        auto const tile = std::ranges::find_if(
            local,
            [&name](SharedTile const& candidate)
            {
                return candidate->entry.name == name;
            }
        );
        if (tile != local.end())
            impl_->send(SharedTile{*tile});
    }

    void FileShelves::arrive(Shipment const& shipment)
    {
        impl_->rest(shipment.from, shipment.entry.name);
        impl_->rest(opposite(shipment.from), shipment.entry.name);
    }

    Nui::val FileShelves::element(Side side) const
    {
        return impl_->shelves[static_cast<std::size_t>(side)];
    }
}
