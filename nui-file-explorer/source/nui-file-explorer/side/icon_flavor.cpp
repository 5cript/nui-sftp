#include <nui-file-explorer/side/icon_flavor.hpp>
#include <nui-file-explorer/side.hpp>

#include <nui/frontend/api/json.hpp>

#include <nui/frontend/api/dom_rect.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/api/abort_signal.hpp>
#include <nui/frontend/api/drag_event.hpp>

#include <cassert>
#include <optional>
#include <string>

using namespace std::string_literals;
using namespace std::chrono_literals;

namespace NuiFileExplorer
{
    namespace
    {
        /**
         * @brief The grid style @p format makes of @p metrics, or no style for a tile size outside the enum.
         */
        template <typename MetricsType, typename FormatterType>
        std::string gridStyleOrDefault(std::optional<MetricsType> const& metrics, FormatterType const& format)
        {
            return metrics.transform(format)
                .or_else(
                    []() -> std::optional<std::string>
                    {
                        assert(false && "tile size outside the enum");
                        Nui::WebApi::Console::error(
                            "Tile size outside the enum, the grid keeps its stylesheet defaults."
                        );
                        return std::string{};
                    }
                )
                .value();
        }

        /**
         * @brief Sets the icon view metrics of @p size as CSS variables of the grid, and its column width.
         */
        std::string iconsGridStyle(TileSize size)
        {
            return gridStyleOrDefault(
                tileMetrics(size),
                [](TileMetrics const& metrics)
                {
                    return fmt::format(
                        "--nui-file-grid-icon-size: {}px; --nui-file-grid-tile-padding: {}px; "
                        "--nui-file-grid-tile-font-size: {}px; --nui-file-grid-tile-radius: {}px; "
                        "--nui-file-grid-tile-label-inset: {}px; grid-template-columns: repeat(auto-fit, {}px);",
                        metrics.iconSize,
                        metrics.verticalPadding,
                        metrics.fontSize,
                        metrics.borderRadius,
                        metrics.labelInset,
                        metrics.tileWidth
                    );
                }
            );
        }

        /**
         * @brief Sets the tiles view metrics of @p size as CSS variables of the grid, and its column width.
         */
        std::string tilesGridStyle(TileSize size)
        {
            return gridStyleOrDefault(
                tilesViewMetrics(size),
                [](TilesViewMetrics const& metrics)
                {
                    return fmt::format(
                        "--nui-file-grid-icon-size: {}px; --nui-file-grid-tile-padding: {}px; "
                        "--nui-file-grid-tile-font-size: {}px; --nui-file-grid-tile-radius: {}px; "
                        "grid-template-columns: repeat(auto-fit, {}px);",
                        metrics.iconSize,
                        metrics.padding,
                        metrics.fontSize,
                        metrics.borderRadius,
                        metrics.tileWidth
                    );
                }
            );
        }
    }

    IconFlavor::IconFlavor(Side& side, Side* otherSide, Layout layout)
        : FlavorImplementation{side, otherSide}
        , layout_{layout}
    {}

    Nui::ElementRenderer IconFlavor::itemLabel(ItemWithInternals const& item) const
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        if (layout_ == Layout::Icons)
            return div{}(item.displayFilename);

        const auto detail = [](bool shown, std::string const& text) -> Nui::ElementRenderer
        {
            if (!shown)
                return Nui::nil();
            return div{class_ = "nui-file-grid-tile-detail"}(text);
        };
        const auto hasDetails = !item.item.isParentLink;
        const auto hasSize = hasDetails && item.item.type != Item::Type::Directory;

        return div{class_ = "nui-file-grid-tile-text"}(
            div{class_ = "nui-file-grid-tile-name"}(item.displayFilename),
            detail(hasSize, item.displaySize),
            detail(hasDetails, item.displayMtime)
        );
    }

    IconFlavor::~IconFlavor()
    {
        if (moveDetector_.wasMoved())
            return;

        mouseMoveAbort_.abort();
        mouseUpAbort_.abort();
        if (gridLayoutObserver_)
            gridLayoutObserver_->disconnect();
    }

    void IconFlavor::onBoxDragMouseMove(Nui::WebApi::MouseEvent event)
    {
        auto grid = gridRef_.lock();
        if (!grid)
            return; // Event fired after unmount?

        auto boxLocked = selectBox_.lock();
        if (!boxLocked)
            return;

        auto scrollContainer = impl().scrollContainer.lock();
        if (!scrollContainer)
            return;

        auto box = boxLocked->val();
        if (std::chrono::steady_clock::now() - mouseDownTime_ > boxDragMinimumTimeToDifferentiateClick)
        {
            if (box["style"]["display"].as<std::string>() != "block" && boxDragActive_)
                box["style"].set("display", "block"s);
        }

        const auto rect = Nui::WebApi::DomRect{grid->val().call<Nui::val>("getBoundingClientRect")};
        const auto currentX = event.clientX() - rect.left();
        const auto currentY = event.clientY() - rect.top();

        const auto x = std::min(startX_, currentX);
        const auto y = std::min(startY_, currentY);
        const auto w = std::abs(currentX - startX_);
        const auto h = std::abs(currentY - startY_);

        box["style"].set("left", fmt::format("{}px", x));
        box["style"].set("top", fmt::format("{}px", y));
        box["style"].set("width", fmt::format("{}px", w));
        box["style"].set("height", fmt::format("{}px", h));
    }

    void IconFlavor::onBoxDragMouseUp(Nui::WebApi::MouseEvent event)
    {
        auto onExit = Nui::ScopeExit{[this]() noexcept
            {
                boxDragActive_ = false;
                mouseMoveAbort_.abort();
                mouseUpAbort_.abort();
                Nui::globalEventContext.executeActiveEventsImmediately();

                // Hide selection box
                auto boxLocked = selectBox_.lock();
                if (!boxLocked)
                    return;

                auto box = boxLocked->val();
                box["style"].set("display", "none");
            }};

        auto grid = gridRef_.lock();
        if (!grid)
            return; // Event fired after unmount?

        auto boxLocked = selectBox_.lock();
        if (!boxLocked)
            return;

        if (std::chrono::steady_clock::now() - mouseDownTime_ < boxDragMinimumTimeToDifferentiateClick)
            return; // not long enough

        // Now we proceed with selection going through, dont do click events:
        shallClick_ = false;

        // Get box rect before display none
        const auto boxRect = Nui::WebApi::DomRect{boxLocked->val().call<Nui::val>("getBoundingClientRect")};

        if (!(event.ctrlKey() || event.metaKey()) || event.shiftKey())
            impl().selectionManager.deselectAll();
        for (auto& item : impl().items.value())
        {
            auto itemElement = item.element.lock();
            if (!itemElement)
                continue;

            const auto itemRect = Nui::WebApi::DomRect{itemElement->val().call<Nui::val>("getBoundingClientRect")};

            const auto intersects =
                !(itemRect.right() < boxRect.left() || itemRect.left() > boxRect.right() ||
                    itemRect.bottom() < boxRect.top() || itemRect.top() > boxRect.bottom());

            if (intersects && !item.item.isParentLink)
                impl().selectionManager.select(item);
        }
    }

    void IconFlavor::onBoxDragStart(Nui::WebApi::MouseEvent event)
    {
        event.stopPropagation();
        boxDragActive_ = true;

        mouseDownTime_ = std::chrono::steady_clock::now();

        auto grid = gridRef_.lock();
        if (!grid)
            return; // Event fired after unmount?

        auto box = selectBox_.lock();
        if (!box)
            return;

        auto scrollContainer = impl().scrollContainer.lock();
        if (!scrollContainer)
            return;

        const auto rect = Nui::WebApi::DomRect{grid->val().call<Nui::val>("getBoundingClientRect")};
        startX_ = event.clientX() - rect.left();
        startY_ = event.clientY() - rect.top();

        auto selectionBox = box->val();
        selectionBox["style"].set("left", fmt::format("{}px", startX_));
        selectionBox["style"].set("top", fmt::format("{}px", startY_));
        selectionBox["style"].set("width", "0px"s);
        selectionBox["style"].set("height", "0px"s);

        auto options = Nui::val::object();

        mouseMoveAbort_ = {};
        options.set("signal", mouseMoveAbort_.signal().val());

        Nui::val::global("window").call<void>(
            "addEventListener",
            "mousemove"s,
            Nui::bind(
                [this](Nui::val event)
                {
                    onBoxDragMouseMove(Nui::WebApi::MouseEvent{std::move(event)});
                },
                std::placeholders::_1
            ),
            options
        );

        auto options2 = Nui::val::object();
        mouseUpAbort_ = {};
        options2.set("signal", mouseUpAbort_.signal().val());

        Nui::val::global("window").call<void>(
            "addEventListener",
            "mouseup"s,
            Nui::bind(
                [this](Nui::val event)
                {
                    onBoxDragMouseUp(Nui::WebApi::MouseEvent{std::move(event)});
                },
                std::placeholders::_1
            ),
            options2
        );
    }

    Nui::ElementRenderer IconFlavor::operator()()
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        if (gridLayoutObserver_)
        {
            gridLayoutObserver_->disconnect();
            gridLayoutObserver_ = {};
        }

        // clang-format off
        return div {
            class_ = "nui-file-grid-icons",
            onClick = [this](Nui::WebApi::MouseEvent event) {
                if (shallClick_)
                    side_->onUneventfulClick();

                event.stopPropagation();
            },
            "contextmenu"_event = [this](Nui::val event) {
                Nui::WebApi::Console::info("Context menu on empty space");
                side_->onContextMenu(nullptr, event);
            },
            "mousedown"_event = [this](WebApi::MouseEvent event) {
                onBoxDragStart(std::move(event));
                shallClick_ = true;
            },
            "dragstart"_event = [this](Nui::WebApi::DragEvent event) {
                onDelegatedDragStart(std::move(event));
            },
            "dragover"_event = [this](Nui::WebApi::DragEvent event) {
                onDelegatedDragOver(std::move(event));
            },
            "dragleave"_event = [this](Nui::WebApi::DragEvent event) {
                onDelegatedDragLeave(std::move(event));
            },
            "drop"_event = [this](Nui::WebApi::DragEvent event) {
                onDelegatedDrop(std::move(event));
            }
        }(
            div{
                class_ = "nui-file-grid-selection-box",
                style = "display: none",
                reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref) {
                    selectBox_ = ref;
                },
            }(),
            div{
                class_ = layout_ == Layout::Tiles
                    ? "nui-file-grid-icons-grid nui-file-grid-tiles"
                    : "nui-file-grid-icons-grid",
                style = observe(impl().tileSize).generate([this]() {
                    if (layout_ == Layout::Tiles)
                        return tilesGridStyle(impl().tileSize.value());
                    return iconsGridStyle(impl().tileSize.value());
                }),
                !(reference = [this](std::weak_ptr<Nui::Dom::BasicElement> const& ref) {
                    gridRef_ = ref;

                    Nui::WebApi::Console::log("Setting up resize observer for icon grid.");
                    gridLayoutObserver_ = std::make_unique<Nui::WebApi::ResizeObserver>(
                        [this](std::vector<Nui::WebApi::ResizeObserverEntry> const&, Nui::WebApi::ResizeObserver const& self) {
                            auto grid = gridRef_.lock();
                            if (!grid)
                            {
                                Nui::WebApi::Console::log("Grid gone, disconnecting resize observer.");
                                self.disconnect();
                                return;
                            }

                            const auto styles = Nui::val::global().call<Nui::val>("getComputedStyle", grid->val());
                            const auto columns = styles["gridTemplateColumns"].as<std::string>();
                            const auto rows = styles["gridTemplateRows"].as<std::string>();

                            const auto columnCount = std::count(columns.begin(), columns.end(), ' ') + 1;
                            const auto rowCount = std::count(rows.begin(), rows.end(), ' ') + 1;

                            impl().selectionManager.setGrid(columnCount, rowCount);
                        }
                    );

                    gridLayoutObserver_->observe(gridRef_.lock()->val());
                })
            }(
                Nui::range(impl().items).before(
                    // Loading placeholder — visually mimics a `..` icon item until the listing
                    // arrives. The `visible` class is gated by the side's debounced loading hint
                    // so fast navigations don't flash this in.
                    div{
                        class_ = observe(impl().showLoadingHint).generate([this]() {
                            return impl().showLoadingHint.value()
                                ? "nui-file-grid-item-icons nui-file-grid-loading-placeholder visible"
                                : "nui-file-grid-item-icons nui-file-grid-loading-placeholder";
                        }),
                    }(
                        div{class_ = "nui-file-grid-loading-placeholder-spinner"}(),
                        div{}("...")
                    )
                ),
                [this](long long index, auto& item) -> Nui::ElementRenderer {
                    // Filter mode (paginated search, committed via Enter/blur): hide
                    // non-matching items, then slice the matches by current page so
                    // pagination keeps working on the filtered view.
                    const auto pageSizeValue = std::max(1, impl().pageSize.value());
                    const long long pageStart =
                        static_cast<long long>(impl().currentPage.value()) * pageSizeValue;
                    const long long pageEnd = pageStart + pageSizeValue;

                    if (!impl().filterQuery.value().empty())
                    {
                        const auto found = impl().filterMatchPosition.find(index);
                        if (found == impl().filterMatchPosition.end())
                            return Nui::nil();
                        if (found->second < pageStart || found->second >= pageEnd)
                            return Nui::nil();
                    }
                    else if (index < pageStart || index >= pageEnd)
                    {
                        return Nui::nil();
                    }
                    return div{
                        class_ = item.observeClassRelevant([&item](){
                            auto searchHighlight = item.searchHighlight();

                            return fmt::format("nui-file-grid-item-icons {} {} {} {}", item.isSelected() ? "selected" : "",
                                searchHighlight == ItemWithInternals::SearchHighlight::Highlight ? "is-highlighted"
                                : searchHighlight == ItemWithInternals::SearchHighlight::Muted ? "is-muted"
                                : "", item.isDropHovered() ? "drop-hovered" : "",
                                item.isPendingDelete() ? "pending-delete" : "");
                        }),
                        onDblClick = [this, &item](Nui::val event){
                            event.call<void>("stopPropagation");
                            side_->closeMenus();
                            impl().model->onActivateItem(item.item);
                        },
                        "contextmenu"_event = [this, &item](Nui::val event){
                            side_->onContextMenu(&item, event);
                        },
                        onClick = [this, &item](Nui::WebApi::MouseEvent event){
                            side_->onItemClicked(item, event);
                        },
                        reference = [&item](std::weak_ptr<Nui::Dom::BasicElement> ref) {
                            item.element = ref;
                        },
                        draggable = "true",
                        "mousedown"_event = [&item](Nui::WebApi::MouseEvent event){
                            if (item.isSelected())
                                event.stopPropagation();
                        },
                        "data-index"_attr = std::to_string(index),
                        "data-type"_attr = fileTypeToString(item.item.type),
                    }(
                        img{
                            src = item.item.icon,
                            draggable = "false",
                            alt = "???",
                            style = item.item.type == Item::Type::Directory
                                ? "--nui-file-grid-icon-filter: hue-rotate(120deg)"
                                : "--nui-file-grid-icon-filter: invert(100%) brightness(2)",
                        }(),
                        itemLabel(item)
                    );
                }
            )
        );
        // clang-format on
    }
}