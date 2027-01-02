#include <nui-file-explorer/file_grid.hpp>
#include <nui-file-explorer/side_columns.hpp>
#include <nui-file-explorer/side/side_host.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/api/dom_rect.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/api/console.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

using namespace std::string_literals;

namespace NuiFileExplorer
{
    struct FileGrid::Implementation : public ISideHost
    {
        SideColumns<Side> columns;
        Nui::Observed<std::vector<SideKindSettings>> kindSettings;
        /**
         * @brief All sides of the columns, a new one is rendered without rendering the others again.
         */
        Nui::Observed<std::vector<std::shared_ptr<Side>>> renderedSides;
        Nui::Observed<bool> hasTwoColumns;
        bool columnChoice;
        Clipboard lastClipboard{};

        std::function<void(bool)> onSidesSwapped{};
        /**
         * @brief Width of the left column in percent, once the user dragged the divider.
         */
        std::optional<double> leftColumnPercent{};
        std::weak_ptr<Nui::Dom::BasicElement> grabber{};
        std::weak_ptr<Nui::Dom::BasicElement> grid{};
        std::weak_ptr<Nui::Dom::BasicElement> divider{};
        bool dragging{false};
        Nui::WebApi::AbortController mouseMoveAbort{};
        Nui::WebApi::AbortController mouseUpAbort{};

        bool checkReferencesForGrab()
        {
            auto grabElement = grabber.lock();
            auto gridElement = grid.lock();
            auto dividerElement = divider.lock();
            if (!grabElement || !gridElement || !dividerElement)
                return false;
            return true;
        }

        Implementation(
            std::shared_ptr<Side> first,
            std::shared_ptr<Side> second,
            std::vector<SideKindSettings> kinds,
            std::function<std::shared_ptr<Side>(SideKind const&)> makeSide
        )
            : columns{std::move(first), std::move(second), makeSide}
            , kindSettings{std::move(kinds)}
            , renderedSides{columns.all()}
            , hasTwoColumns{columns.hasTwoColumns()}
            , columnChoice{static_cast<bool>(makeSide)}
        {
            for (auto const& side : columns.all())
                side->initialize(*this);
            showColumns();
        }

        Side* shownNextTo(Side const& side) override
        {
            return columns.shownNextTo(side);
        }

        Side* partnerOf(Side const& side) override
        {
            return columns.partnerOf(side);
        }

        Side* firstOf(SideKind const& kind) override
        {
            return columns.firstOf(kind);
        }

        Nui::Observed<std::vector<SideKindSettings>> const& kinds() const override
        {
            return kindSettings;
        }

        Side* findSide(SideId const& id) override
        {
            return columns.find(id);
        }

        Clipboard& clipboard() override
        {
            return lastClipboard;
        }

        bool offersColumnChoice() const override
        {
            return columnChoice;
        }

        std::vector<Side*> shownSides() const
        {
            std::vector<Side*> result;
            for (const auto column : {Column::Left, Column::Right})
            {
                if (auto* const side = columns.shownIn(column))
                    result.push_back(side);
            }
            return result;
        }

        void toggleOtherColumn(Side& side) override
        {
            changeColumns(
                [this, &side]()
                {
                    const auto column = columns.columnOf(side);
                    if (columns.hasTwoColumns() && column)
                        columns.showOnly(*column);
                    else
                        columns.showBoth();
                }
            );
        }

        void showInColumnOf(Side& side, SideKind const& kind) override
        {
            const auto column = columns.columnOf(side);
            if (!column)
                return;
            changeColumns(
                [this, &kind, column]()
                {
                    columns.show(kind, *column);
                }
            );
            if (auto* const shown = columns.shownIn(*column))
                shown->focus();
        }

        Side* reveal(SideKind const& kind)
        {
            Side* result = nullptr;
            changeColumns(
                [this, &kind, &result]()
                {
                    result = columns.reveal(kind);
                }
            );
            return result;
        }

        bool restore(FileGridLayout const& layout)
        {
            bool isRestored = false;
            changeColumns(
                [this, &layout, &isRestored]()
                {
                    isRestored = columns.restore(layout.columns);
                    if (isRestored)
                        leftColumnPercent = layout.leftColumnPercent;
                }
            );
            applyColumnSplit();
            return isRestored;
        }

        /**
         * @brief Runs @p change and shows the columns it leaves. A side that was hidden comes back as the user left it,
         *        with a new listing. One made by @p change starts in the directory of the first side of its kind.
         */
        void changeColumns(std::function<void()> const& change)
        {
            closeMenus();
            const auto shownBefore = shownSides();
            const auto madeBefore = columns.all().size();
            change();
            for (auto const& side : columns.all() | std::views::drop(madeBefore))
            {
                side->initialize(*this);
                renderedSides.push_back(side);
                if (const auto directory = columns.firstOf(side->identity().kind)->path(); !directory.empty())
                    side->model().startIn(directory);
            }
            for (auto const& side : columns.all() | std::views::take(madeBefore))
            {
                const bool isShownAgain = columns.columnOf(*side) && !std::ranges::contains(shownBefore, side.get());
                if (isShownAgain && !side->path().empty())
                    side->model().onOutdated();
            }
            showColumns();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Tells the sides which columns show them. They follow on the next sync of events.
         */
        void showColumns()
        {
            hasTwoColumns = columns.hasTwoColumns();
            for (auto const& side : columns.all())
            {
                auto const* const nextTo = columns.shownNextTo(*side);
                side->showInColumn(
                    columns.columnOf(*side), nextTo ? std::optional{nextTo->identity().kind} : std::nullopt
                );
            }
        }

        void closeMenus()
        {
            for (auto const& side : columns.all())
            {
                side->closeMenus();
                side->closePathSuggestions();
            }
        }

        std::string gridColumns() const
        {
            if (!hasTwoColumns.value())
                return "grid-template-columns: 1fr";
            if (!leftColumnPercent)
                return "grid-template-columns: 1fr 1fr";
            return fmt::format("grid-template-columns: {}% {}%", *leftColumnPercent, 100. - *leftColumnPercent);
        }

        std::string dividerStyle() const
        {
            if (!hasTwoColumns.value())
                return "display: none";
            if (!leftColumnPercent)
                return "left: 50%";
            return fmt::format("left: {}%", *leftColumnPercent);
        }

        /**
         * @brief Moves the rendered columns, divider and grabber to leftColumnPercent.
         */
        void applyColumnSplit() const
        {
            if (!leftColumnPercent || !hasTwoColumns.value())
                return;
            const auto percent = fmt::format("{}%", *leftColumnPercent);
            if (auto element = grid.lock(); element)
                element->val()["style"].set(
                    "gridTemplateColumns", fmt::format("{} {}%", percent, 100. - *leftColumnPercent)
                );
            for (auto const& weakElement : {divider, grabber})
            {
                if (auto element = weakElement.lock(); element)
                    element->val()["style"].set("left", percent);
            }
        }

        /**
         * @brief Shows the sides in swapped columns or not, each side keeps the width the user dragged it to. The
         * columns follow on the next sync of events, the sides are not rendered again.
         */
        void showSwapped(bool doSwap)
        {
            if (!columns.showFirstKindOnRight(doSwap))
                return;
            if (leftColumnPercent)
            {
                leftColumnPercent = 100. - *leftColumnPercent;
                applyColumnSplit();
            }
            showColumns();
        }

        void swapColumns() override
        {
            const auto isSwapped = columns.isFirstKindOnRight();
            if (!isSwapped)
                return;
            showSwapped(!*isSwapped);
            if (onSidesSwapped)
                onSidesSwapped(!*isSwapped);
        }
    };

    FileGrid::FileGrid(
        std::shared_ptr<Side> first,
        std::shared_ptr<Side> second,
        std::vector<SideKindSettings> kinds,
        std::function<std::shared_ptr<Side>(SideKind const&)> makeSide
    )
        : impl_(
              std::make_unique<
                  Implementation>(std::move(first), std::move(second), std::move(kinds), std::move(makeSide))
          )
    {}
    FileGrid::~FileGrid()
    {
        if (moveDetector_.wasMoved())
            return;

        impl_->mouseUpAbort.abort();
        impl_->mouseMoveAbort.abort();
    }
    FileGrid::FileGrid(FileGrid&&) = default;
    FileGrid& FileGrid::operator=(FileGrid&&) = default;

    Side* FileGrid::findSide(SideId const& id)
    {
        return impl_->findSide(id);
    }

    std::vector<Side*> FileGrid::sides() const
    {
        std::vector<Side*> result;
        std::ranges::transform(impl_->columns.all(), std::back_inserter(result), &std::shared_ptr<Side>::get);
        return result;
    }

    std::vector<Side*> FileGrid::shownSides() const
    {
        return impl_->shownSides();
    }

    Side* FileGrid::reveal(SideKind const& kind)
    {
        return impl_->reveal(kind);
    }

    FileGridLayout FileGrid::layout() const
    {
        return {.columns = impl_->columns.layout(), .leftColumnPercent = impl_->leftColumnPercent};
    }

    bool FileGrid::restore(FileGridLayout const& layout)
    {
        return impl_->restore(layout);
    }

    std::optional<CopiedItems> FileGrid::copiedItems() const
    {
        auto const& clipboard = impl_->lastClipboard;
        const auto all = sides();
        const auto source = std::ranges::find(all, impl_->findSide(clipboard.source));
        if (clipboard.items.empty() || source == all.end())
            return std::nullopt;
        return CopiedItems{
            .side = static_cast<std::size_t>(std::ranges::distance(all.begin(), source)),
            .items = clipboard.items,
            .cut = clipboard.cut,
        };
    }

    void FileGrid::copiedItems(CopiedItems copied)
    {
        const auto all = sides();
        if (copied.side >= all.size())
            return;
        impl_->lastClipboard = {
            .source = all[copied.side]->identity().id,
            .items = std::move(copied.items),
            .cut = copied.cut,
            .sequence = impl_->lastClipboard.sequence + 1,
        };
    }

    void FileGrid::kinds(std::vector<SideKindSettings> value)
    {
        impl_->kindSettings = std::move(value);
    }

    void FileGrid::onUneventfulClick()
    {
        for (auto* const side : shownSides())
            side->onUneventfulClick();
    }

    void FileGrid::closeMenus()
    {
        impl_->closeMenus();
    }

    void FileGrid::swapSides(bool doSwap)
    {
        impl_->showSwapped(doSwap);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void FileGrid::onSidesSwapped(std::function<void(bool)> callback)
    {
        impl_->onSidesSwapped = std::move(callback);
    }

    void FileGrid::texts(Texts const& value)
    {
        for (auto* const side : sides())
            side->texts(value);
    }

    Nui::ElementRenderer FileGrid::operator()(std::vector<Nui::Attribute>&& attributes)
    {
        using namespace std::string_literals;
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        attributes.emplace_back(
            onClick =
                [this](Nui::val)
            {
                onUneventfulClick();
            }
        );
        attributes.emplace_back(class_ = "nui-file-grid nui-file-grid-background");

        impl_->mouseUpAbort.abort();
        impl_->mouseMoveAbort.abort();
        impl_->dragging = false;

        const auto dividerStyle = [this]()
        {
            return style =
                       observe(impl_->hasTwoColumns)
                           .generate(
                               [this]()
                               {
                                   return impl_->dividerStyle();
                               }
                           );
        };

        // clang-format off
        return div {
            std::move(attributes)
        }(
            div{
                class_ = "nui-file-grid-content",
                style = observe(impl_->hasTwoColumns).generate([this]() {
                    return impl_->gridColumns();
                }),
                reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                    impl_->grid = elem;
                }
            }(
                range(impl_->renderedSides).after(
                    div{
                        class_ = "nui-file-grid-divider",
                        dividerStyle(),
                        reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                            impl_->divider = elem;
                        }
                    }(),
                    div{
                        class_ = "nui-file-grid-grabber",
                        dividerStyle(),
                        reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                            impl_->grabber = elem;

                            // A grabber rendered again replaces the listeners of the one before.
                            impl_->mouseMoveAbort.abort();
                            impl_->mouseUpAbort.abort();

                            auto options = Nui::val::object();
                            impl_->mouseMoveAbort = {};
                            options.set("signal", impl_->mouseMoveAbort.signal().val());

                            Nui::val::global("window").call<void>(
                                "addEventListener",
                                "mousemove"s,
                                Nui::bind(
                                    [this](Nui::val rawEvent)
                                    {
                                        Nui::WebApi::MouseEvent event{std::move(rawEvent)};
                                        if (!impl_->checkReferencesForGrab())
                                            return;

                                        if (!impl_->dragging)
                                            return;

                                        auto grid = impl_->grid.lock();
                                        const auto rect = Nui::WebApi::DomRect{grid->val().call<Nui::val>("getBoundingClientRect")};
                                        const auto x = event.clientX() - rect.left();
                                        impl_->leftColumnPercent = std::max(10., std::min(90., (x / rect.width()) * 100.));
                                        impl_->applyColumnSplit();
                                    },
                                    std::placeholders::_1
                                ),
                                options
                            );

                            auto options2 = Nui::val::object();
                            impl_->mouseUpAbort = {};
                            options2.set("signal", impl_->mouseUpAbort.signal().val());

                            Nui::val::global("window").call<void>(
                                "addEventListener",
                                "mouseup"s,
                                Nui::bind(
                                    [this](Nui::val)
                                    {
                                        if (!impl_->checkReferencesForGrab())
                                            return;
                                        impl_->dragging = false;
                                    },
                                    std::placeholders::_1
                                ),
                                options2
                            );
                        },
                        !("mousedown"_event = [this](Nui::WebApi::MouseEvent) {
                            impl_->dragging = true;
                        })
                    }()
                ),
                [](long long, auto const& side) -> Nui::ElementRenderer {
                    return (*side)();
                }
            )
        );
        // clang-format on
    }
}