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
#include <string>
#include <utility>

using namespace std::string_literals;

namespace NuiFileExplorer
{
    struct FileGrid::Implementation : public ISideHost
    {
        SideColumns<Side> columns;
        /**
         * @brief All sides of the columns, a new one is rendered without rendering the others again.
         */
        Nui::Observed<std::vector<std::shared_ptr<Side>>> renderedSides;
        Nui::Observed<bool> hasTwoColumns;
        bool columnChoice;
        Clipboard lastClipboard{};

        bool swapSides{false};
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
            std::function<std::shared_ptr<Side>(SideKind const&)> makeSide
        )
            : columns{std::move(first), std::move(second), makeSide}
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

        void toggleOtherColumn(Side& side) override
        {
            closeMenus();
            if (columns.hasTwoColumns())
                hideColumnNextTo(side);
            else
                showColumnNextTo(side);
            showColumns();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        void hideColumnNextTo(Side const& side)
        {
            if (const auto column = columns.columnOf(side))
                columns.showOnly(*column);
        }

        /**
         * @brief Shows the hidden side as the user left it, with a new listing. A side made for this starts in the
         * directory of @p side.
         */
        void showColumnNextTo(Side& side)
        {
            const auto madeBefore = columns.all().size();
            columns.showBoth();
            auto* const other = columns.shownNextTo(side);
            if (!other)
                return;
            if (columns.all().size() == madeBefore)
            {
                if (!other->path().empty())
                    other->model().onOutdated();
                return;
            }
            other->initialize(*this);
            renderedSides.push_back(columns.all().back());
            if (!side.path().empty())
                other->path(side.path());
        }

        /**
         * @brief Tells the sides which columns show them. They follow on the next sync of events.
         */
        void showColumns()
        {
            hasTwoColumns = columns.hasTwoColumns();
            for (auto const& side : columns.all())
                side->showInColumn(columns.columnOf(*side), !columns.hasTwoColumns());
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
            if (doSwap == swapSides)
                return;
            swapSides = doSwap;
            if (leftColumnPercent)
            {
                leftColumnPercent = 100. - *leftColumnPercent;
                applyColumnSplit();
            }
            columns.swap();
            showColumns();
        }

        /**
         * @brief The user picked the origin of the other side in the origin menu of a side.
         */
        void swapByUser()
        {
            showSwapped(!swapSides);
            if (onSidesSwapped)
                onSidesSwapped(swapSides);
        }
    };

    FileGrid::FileGrid(
        std::shared_ptr<Side> first,
        std::shared_ptr<Side> second,
        std::function<std::shared_ptr<Side>(SideKind const&)> makeSide
    )
        : impl_(std::make_unique<Implementation>(std::move(first), std::move(second), std::move(makeSide)))
    {
        if (!impl_->columns.hasTwoColumns())
            return;
        for (auto* const side : sides())
        {
            side->onSwapRequested(
                [impl = impl_.get()]()
                {
                    impl->swapByUser();
                }
            );
        }
    }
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
        std::vector<Side*> result;
        for (const auto column : {Column::Left, Column::Right})
        {
            if (auto* const side = impl_->columns.shownIn(column))
                result.push_back(side);
        }
        return result;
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

    bool FileGrid::sidesSwapped() const
    {
        return impl_->swapSides;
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
            return style = observe(impl_->hasTwoColumns).generate([this]() {
                return impl_->dividerStyle();
            });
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