#include <frontend/components/hex_view.hpp>
#include <frontend/monaco_glue.hpp>
#include <frontend/test_injections.hpp>
#include <text_document/hex_view.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Components
{
    namespace
    {
        using MonacoGlue::isSet;

        /** @brief The characters of the element that measures the font. */
        constexpr std::size_t probeLength = 10u;

        /**
         * @brief A new element of the page, with the test id @p testId in a test build.
         */
        Nui::val makeElement(std::string const& tag, std::string const& className, [[maybe_unused]] char const* testId)
        {
            auto element = Nui::val::global("document").call<Nui::val>("createElement", tag);
            element.set("className", className);
            TEST_ONLY(element["dataset"].set("testId", std::string{testId});)
            return element;
        }

        /**
         * @brief The step of the cursor the key @p key stands for, with Ctrl or Cmd when @p control.
         */
        std::optional<TextDocument::HexMove> moveOf(std::string_view key, bool control)
        {
            using TextDocument::HexMove;
            if (key == "ArrowLeft")
                return HexMove::Left;
            if (key == "ArrowRight")
                return HexMove::Right;
            if (key == "ArrowUp")
                return HexMove::Up;
            if (key == "ArrowDown")
                return HexMove::Down;
            if (key == "PageUp")
                return HexMove::PageUp;
            if (key == "PageDown")
                return HexMove::PageDown;
            if (key == "Home")
                return control ? HexMove::DocumentStart : HexMove::RowStart;
            if (key == "End")
                return control ? HexMove::DocumentEnd : HexMove::RowEnd;
            return std::nullopt;
        }
    }

    struct HexView::Implementation
    {
        /**
         * @brief A row element and what it shows. Row r of the bytes always takes the same element, r modulo the
         *        number of elements, so scrolling writes only the rows that come into sight.
         */
        struct ShownRow
        {
            /** @brief The row, placed at its own height. */
            Nui::val element;
            /** @brief The offset of the row's first byte. */
            Nui::val offsetPane;
            /** @brief The bytes as hex digits. */
            Nui::val hexPane;
            /** @brief The bytes as ASCII. */
            Nui::val asciiPane;
            /** @brief The offset of its first byte, nothing while it is hidden. */
            std::optional<std::size_t> start{};
            /** @brief Its distance from the first row's top, in pixels. */
            double top{-1.0};
            std::string hexMarkup{};
            std::string asciiMarkup{};
        };

        Documents::DocumentStore* store;
        Ids::DocumentId id;
        std::function<void()> onSave;
        /** @brief The scrolling element, undefined until it is on the page. */
        Nui::val view{Nui::val::undefined()};
        /** @brief Measures a character and a row in the view's font. */
        Nui::val probe{Nui::val::undefined()};
        /** @brief As high as all rows together, so the view scrolls through them. */
        Nui::val sizer{Nui::val::undefined()};
        /** @brief Holds the rows in sight, each placed at its own height. */
        Nui::val rowsLayer{Nui::val::undefined()};
        Nui::val resizeObserver{Nui::val::undefined()};
        std::vector<ShownRow> shownRows{};
        Nui::Observed<TextDocument::BytesPerRow> bytesPerRow{TextDocument::BytesPerRow::Sixteen};
        double characterWidth{0.0};
        double rowHeight{0.0};
        /** @brief The space above the first row and below the last, in pixels. */
        double padding{0.0};
        /** @brief Shows the rows anew when the cursor moves, also when the store moved it. */
        Nui::ListenRemover<Nui::Observed<std::size_t>> cursorListener{};
        /** @brief Shows the rows anew when the bytes change. */
        Nui::ListenRemover<Nui::Observed<std::uint64_t>> bytesListener{};

        Implementation(Documents::DocumentStore* store, Ids::DocumentId id, std::function<void()> onSave)
            : store{store}
            , id{std::move(id)}
            , onSave{std::move(onSave)}
        {}

        ~Implementation()
        {
            if (isSet(resizeObserver))
                resizeObserver.call<void>("disconnect");
        }

        Implementation(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        void attach(Nui::val element, Documents::Document const& document)
        {
            if (isSet(view))
                return;
            view = std::move(element);
            probe = makeElement("div", "hex-view-row hex-view-probe", "hex-probe");
            probe.set("textContent", std::string(probeLength, '0'));
            probe.call<void>("setAttribute", std::string{"aria-hidden"}, std::string{"true"});
            sizer = makeElement("div", "hex-view-sizer", "hex-sizer");
            rowsLayer = makeElement("div", "hex-view-rows", "hex-rows");
            sizer.call<void>("appendChild", rowsLayer);
            view.call<void>("appendChild", probe);
            view.call<void>("appendChild", sizer);

            cursorListener = Nui::smartListen(
                document.hexCursor,
                [this](std::size_t)
                {
                    render();
                }
            );
            bytesListener = Nui::smartListen(
                document.hexBytesChanges,
                [this](std::uint64_t)
                {
                    render();
                }
            );
            // Called once at the start too.
            resizeObserver = Nui::val::global("ResizeObserver")
                                 .new_(Nui::bind(
                                     [this](Nui::val const&)
                                     {
                                         resized();
                                     },
                                     std::placeholders::_1
                                 ));
            resizeObserver.call<void>("observe", view);
        }

        /**
         * @brief Takes the size of a character and of a row from the probe, false while the view is not shown.
         */
        bool measure()
        {
            const auto box = probe.call<Nui::val>("getBoundingClientRect");
            const auto width = box["width"].as<double>();
            const auto height = box["height"].as<double>();
            if (width <= 0.0 || height <= 0.0)
                return false;
            characterWidth = width / static_cast<double>(probeLength);
            rowHeight = height;
            padding = rowsLayer["offsetTop"].as<double>();
            return true;
        }

        void resized()
        {
            if (!isSet(view) || !measure())
                return;
            const auto fitting =
                TextDocument::bytesPerRowFor(view["clientWidth"].as<double>() / characterWidth);
            if (fitting != bytesPerRow.value())
            {
                bytesPerRow = fitting;
                Nui::globalEventContext.executeActiveEventsImmediately();
                // The cursor stays on its byte, which is in another row now.
                render();
                revealCursor();
            }
            render();
        }

        ShownRow makeRow()
        {
            ShownRow row{
                .element = makeElement("div", "hex-view-row", "hex-row"),
                .offsetPane = makeElement("span", "hex-view-offset", "hex-row-offset"),
                .hexPane = makeElement("span", "hex-view-bytes", "hex-row-bytes"),
                .asciiPane = makeElement("span", "hex-view-ascii", "hex-row-ascii"),
            };
            row.hexPane["dataset"].set("pane", std::string{"bytes"});
            row.asciiPane["dataset"].set("pane", std::string{"ascii"});
            row.element.call<void>("append", row.offsetPane, row.hexPane, row.asciiPane);
            row.element.set("hidden", true);
            rowsLayer.call<void>("appendChild", row.element);
            return row;
        }

        void showRow(
            ShownRow& shown,
            std::string_view bytes,
            std::size_t row,
            TextDocument::BytesPerRow perRow,
            std::size_t cursor
        )
        {
            auto markup = TextDocument::formatHexRowMarkup(bytes, row, perRow, cursor);
            if (!markup)
            {
                if (shown.start)
                    shown.element.set("hidden", true);
                shown.start.reset();
                return;
            }
            const auto start = row * static_cast<std::size_t>(perRow);
            if (shown.start != start)
            {
                if (!shown.start)
                    shown.element.set("hidden", false);
                shown.offsetPane.set("textContent", TextDocument::formatOffset(start));
                shown.start = start;
            }
            const auto top = static_cast<double>(row) * rowHeight;
            if (shown.top != top)
            {
                shown.element["style"].set("transform", fmt::format("translateY({}px)", top));
                shown.top = top;
            }
            if (markup->hex != shown.hexMarkup)
            {
                shown.hexPane.set("innerHTML", markup->hex);
                shown.hexMarkup = std::move(markup->hex);
            }
            if (markup->ascii != shown.asciiMarkup)
            {
                shown.asciiPane.set("innerHTML", markup->ascii);
                shown.asciiMarkup = std::move(markup->ascii);
            }
        }

        /**
         * @brief Shows the rows in sight: their bytes, the cursor, and the view as high as all rows.
         */
        void render()
        {
            auto const* const document = store->find(id);
            if (document == nullptr || !isSet(view) || rowHeight <= 0.0)
                return;
            const auto bytes = Documents::hexBytesOf(*document);
            const auto perRow = bytesPerRow.value();
            const auto rowCount = TextDocument::hexRowCount(bytes.size(), perRow);
            sizer["style"].set("height", fmt::format("{}px", static_cast<double>(rowCount) * rowHeight + 2.0 * padding));
            const auto scrolled = std::max(view["scrollTop"].as<double>() - padding, 0.0);
            const auto first = static_cast<std::size_t>(scrolled / rowHeight);
            const auto inSight =
                static_cast<std::size_t>(std::ceil(view["clientHeight"].as<double>() / rowHeight)) + 1u;
            while (shownRows.size() < inSight)
                shownRows.push_back(makeRow());
            const auto slots = shownRows.size();
            for (auto row = first; row < first + slots; ++row)
                showRow(shownRows[row % slots], bytes, row, perRow, document->hexCursor.value());
        }

        /**
         * @brief Scrolls the cursor's row into sight where it is not.
         */
        void revealCursor()
        {
            auto const* const document = store->find(id);
            if (document == nullptr || !isSet(view) || rowHeight <= 0.0)
                return;
            const auto row = document->hexCursor.value() / static_cast<std::size_t>(bytesPerRow.value());
            const auto top = padding + static_cast<double>(row) * rowHeight;
            const auto scrollTop = view["scrollTop"].as<double>();
            const auto height = view["clientHeight"].as<double>();
            if (top < scrollTop)
                view.set("scrollTop", top - padding);
            else if (top + rowHeight > scrollTop + height)
                view.set("scrollTop", top + rowHeight + padding - height);
        }

        /**
         * @brief The rows a page holds, at least one.
         */
        std::size_t pageRows() const
        {
            if (rowHeight <= 0.0)
                return 1u;
            const auto rows = static_cast<std::size_t>(view["clientHeight"].as<double>() / rowHeight);
            return rows > 1u ? rows - 1u : 1u;
        }

        void moveCursor(std::size_t offset)
        {
            store->setHexCursor(id, offset);
            render();
            revealCursor();
            render();
        }

        void keyDown(Nui::val const& event)
        {
            const auto key = event["key"].as<std::string>();
            const auto control = event["ctrlKey"].as<bool>() || event["metaKey"].as<bool>();
            if (control && (key == "s" || key == "S"))
            {
                event.call<void>("preventDefault");
                return onSave();
            }
            const auto move = moveOf(key, control);
            auto const* const document = store->find(id);
            if (!move || document == nullptr)
                return;
            event.call<void>("preventDefault");
            moveCursor(TextDocument::movedHexCursor(
                document->hexCursor.value(),
                Documents::hexBytesOf(*document).size(),
                bytesPerRow.value(),
                *move,
                pageRows()
            ));
        }

        /**
         * @brief Puts the cursor on the byte clicked with the main button in either pane.
         */
        void mouseDown(Nui::val const& event)
        {
            if (event["button"].as<int>() != 0)
                return;
            const auto target = event["target"];
            const auto pane = target["parentElement"];
            if (!isSet(pane) || !pane["dataset"]["pane"].isString())
                return;
            const auto rowElement = pane["parentElement"];
            std::size_t column = 0u;
            for (auto sibling = target["previousElementSibling"]; isSet(sibling);
                 sibling = sibling["previousElementSibling"])
            {
                ++column;
            }
            for (auto const& shown : shownRows)
            {
                if (shown.start && shown.element.strictlyEquals(rowElement))
                    return moveCursor(*shown.start + column);
            }
        }

        void focus()
        {
            if (!isSet(view))
                return;
            auto options = Nui::val::object();
            options.set("preventScroll", true);
            view.call<void>("focus", options);
        }
    };

    HexView::HexView(Documents::DocumentStore* store, Ids::DocumentId id, std::function<void()> onSave)
        : impl_{std::make_unique<Implementation>(store, std::move(id), std::move(onSave))}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(HexView);

    void HexView::show()
    {
        impl_->resized();
        impl_->revealCursor();
        impl_->render();
        impl_->focus();
    }

    void HexView::focus()
    {
        impl_->focus();
    }

    Nui::ElementRenderer HexView::operator()(Documents::Document const& document)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = observe(impl_->bytesPerRow).generate([](TextDocument::BytesPerRow perRow) {
                return perRow == TextDocument::BytesPerRow::Sixteen ? "hex-view hex-view-sixteen" : "hex-view";
            }),
            TEST_ID("document-hex")
            TEST_ATTRIBUTE("bytes-per-row", observe(impl_->bytesPerRow).generate([](TextDocument::BytesPerRow perRow) {
                return std::to_string(static_cast<int>(perRow));
            }))
            TEST_ATTRIBUTE("cursor", document.hexCursor)
            tabIndex = 0,
            "aria-label"_attr = language->get("documentEditor", "hexView"),
            "hidden"_prop = observe(document.mode).generate([](TextDocument::DocumentMode mode) {
                return mode != TextDocument::DocumentMode::Hex;
            }),
            onScroll = [this]() {
                impl_->render();
            },
            onKeyDown = [this](Nui::val event) {
                impl_->keyDown(event);
            },
            onMouseDown = [this](Nui::val event) {
                impl_->mouseDown(event);
            },
            reference.onMaterialize([this, &document](Nui::val element) {
                impl_->attach(std::move(element), document);
            }),
        }();
        // clang-format on
    }
}
