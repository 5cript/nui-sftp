#include <frontend/components/hex_find.hpp>
#include <frontend/components/hex_go_to.hpp>
#include <frontend/components/hex_view.hpp>
#include <frontend/close_tab_rules.hpp>
#include <frontend/monaco_glue.hpp>
#include <frontend/notifications.hpp>
#include <frontend/test_injections.hpp>
#include <text_document/hex_view.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <fmt/format.h>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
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
         * @brief The bytes per row the setting @p setting asks for, nothing for the width rule.
         */
        std::optional<TextDocument::BytesPerRow> bytesPerRowOf(Persistence::HexBytesPerRow setting)
        {
            switch (setting)
            {
                case Persistence::HexBytesPerRow::Eight:
                    return TextDocument::BytesPerRow::Eight;
                case Persistence::HexBytesPerRow::Sixteen:
                    return TextDocument::BytesPerRow::Sixteen;
                case Persistence::HexBytesPerRow::Automatic:
                    break;
            }
            return std::nullopt;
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

        /**
         * @brief The pane of the view @p target is in, nothing outside the panes.
         */
        std::optional<TextDocument::HexPane> paneOf(Nui::val const& target)
        {
            for (auto const& element : {target, target["parentElement"]})
            {
                if (!isSet(element) || !element["dataset"]["pane"].isString())
                    continue;
                const auto name = element["dataset"]["pane"].as<std::string>();
                if (name == "ascii")
                    return TextDocument::HexPane::Ascii;
                if (name == "bytes")
                    return TextDocument::HexPane::Bytes;
                return std::nullopt;
            }
            return std::nullopt;
        }

        /**
         * @brief Pixels the view scrolls per frame while a drag is @p distance pixels above or below it.
         */
        double autoScrollStep(double distance, double rowHeight)
        {
            return std::clamp(distance / 2.0, 2.0, rowHeight * 8.0);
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
        std::function<void()> onSaveAs;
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
        /** @brief What the setting asks for, nothing for 16 or 8 by the view's width. */
        std::optional<TextDocument::BytesPerRow> fixedBytesPerRow{};
        /** @brief Applies changed editor settings: the font and the bytes per row. */
        Nui::ListenRemover<Nui::Observed<Persistence::EditorOptions>> optionsListener{};
        double characterWidth{0.0};
        double rowHeight{0.0};
        /** @brief The space above the first row and below the last, in pixels. */
        double padding{0.0};
        /** @brief The space above the first row for the widget floating over the rows while one is open, in pixels. */
        double widgetSpace{0.0};
        /** @brief Shows the rows anew when the cursor moves, also when the store moved it. */
        Nui::ListenRemover<Nui::Observed<std::size_t>> cursorListener{};
        /** @brief Shows the rows anew when the bytes change. */
        Nui::ListenRemover<Nui::Observed<std::uint64_t>> bytesListener{};
        /** @brief Shows the rows anew when the selection starts or ends. */
        Nui::ListenRemover<Nui::Observed<std::optional<std::size_t>>> anchorListener{};
        /** @brief The pane the cursor is in, which Copy copies from. */
        Nui::Observed<TextDocument::HexPane> pane{TextDocument::HexPane::Bytes};
        /** @brief Where the drag of the main button started, nothing while there is none. */
        std::optional<std::size_t> dragAnchor{};
        /** @brief Where the pointer last was during a drag, from the viewport's left. */
        double pointerX{0.0};
        /** @brief Where the pointer last was during a drag, from the viewport's top. */
        double pointerY{0.0};
        /** @brief Scrolls the view while a drag is above or below it, one step per frame. */
        Nui::val frameCallback{Nui::val::undefined()};
        /** @brief The pending frame of frameCallback. */
        std::optional<int> frame{};
        /** @brief Counts the copies the clipboard took. */
        Nui::Observed<std::uint64_t> copies{0u};
        /** @brief Counts a copy the clipboard took, for every copy. */
        Nui::val copiedCallback{Nui::val::undefined()};
        /** @brief Tells that the clipboard refused a copy, for every copy. */
        Nui::val copyFailedCallback{Nui::val::undefined()};
        /** @brief Announces the cursor when it goes to the other pane. */
        Nui::ListenRemover<Nui::Observed<TextDocument::HexPane>> paneListener{};
        /** @brief The polite live region that tells screen readers where the cursor went, undefined until shown. */
        Nui::val announcer{Nui::val::undefined()};
        /** @brief Part of the view's description: where the cursor is, read when the view takes the focus. */
        Nui::val position{Nui::val::undefined()};
        /** @brief What screen readers last heard of the cursor, by the live region or the view's description. */
        std::string spoken{};
        /** @brief Announces the cursor once the task that moved it ends, so its steps make one announcement. */
        Nui::val announceCallback{Nui::val::undefined()};
        /** @brief Whether announceCallback is queued. */
        bool announcePending{false};
        /** @brief Whether the page runs on macOS, where the shortcuts take Cmd as Monaco's do. */
        bool macOs{CloseTab::isMacOsUserAgent(Nui::val::global("navigator")["userAgent"].as<std::string>())};
        /** @brief Keeps the clipboard's late answers from a destroyed view. */
        Utility::LifetimeToken lifetime{};
        HexFind find;
        HexGoTo goTo;

        Implementation(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void()> onSave,
            std::function<void()> onSaveAs
        )
            : store{store}
            , id{std::move(id)}
            , onSave{std::move(onSave)}
            , onSaveAs{std::move(onSaveAs)}
            , find{
                  store,
                  this->id,
                  [this](TextDocument::HexRange match, TextDocument::HexPane matchPane)
                  {
                      showSelected(match, matchPane);
                  },
                  widgetEvents()
              }
            , goTo{
                  store,
                  this->id,
                  [this](std::size_t offset)
                  {
                      moveCursor(offset);
                      focus();
                  },
                  widgetEvents()
              }
        {}

        /**
         * @brief What the find widget and Go to offset tell the view: it makes room for them and marks anew, takes
         *        the focus back, and takes the editor's keys in their fields.
         */
        HexWidgetEvents widgetEvents()
        {
            return {
                .onChange =
                    [this]()
                {
                    makeRoomForWidgets();
                    render();
                },
                .onClose =
                    [this]()
                {
                    focus();
                },
                .onKey =
                    [this](Nui::WebApi::KeyboardEvent const& event)
                {
                    return editorKey(event);
                },
            };
        }

        ~Implementation()
        {
            if (isSet(resizeObserver))
                resizeObserver.call<void>("disconnect");
            if (frame)
                Nui::val::global("cancelAnimationFrame")(*frame);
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
            applyOptions(store->editorOptions().value());

            optionsListener = Nui::smartListen(
                store->editorOptions(),
                [this](Persistence::EditorOptions const& options)
                {
                    applyOptions(options);
                    resized();
                }
            );

            cursorListener = Nui::smartListen(
                document.hexCursor,
                [this](std::size_t)
                {
                    render();
                    queueAnnouncement();
                }
            );
            bytesListener = Nui::smartListen(
                document.hexBytesChanges,
                [this](std::uint64_t)
                {
                    render();
                    queueAnnouncement();
                }
            );
            anchorListener = Nui::smartListen(
                document.hexAnchor,
                [this](std::optional<std::size_t> const&)
                {
                    render();
                    queueAnnouncement();
                }
            );
            paneListener = Nui::smartListen(
                pane,
                [this](TextDocument::HexPane)
                {
                    queueAnnouncement();
                }
            );
            announceCallback = Nui::bind(lifetime.guarded(
                [this]()
                {
                    announcePending = false;
                    announce();
                }
            ));
            frameCallback = Nui::bind(
                [this](Nui::val const&)
                {
                    frame.reset();
                    autoScroll();
                },
                std::placeholders::_1
            );
            copiedCallback = Nui::bind(
                lifetime.guarded(
                    [this](Nui::val const&)
                    {
                        copies = copies.value() + 1u;
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    }
                ),
                std::placeholders::_1
            );
            copyFailedCallback = Nui::bind(
                [](Nui::val const& error)
                {
                    Notifications::error(
                        fmt::format(
                            fmt::runtime(language->get("documentEditor", "hexCopyFailed")),
                            error.call<std::string>("toString")
                        )
                    );
                },
                std::placeholders::_1
            );
            // Called once at the start too, with the entries and the observer.
            resizeObserver = Nui::val::global("ResizeObserver")
                                 .new_(
                                     Nui::bind(
                                         [this](Nui::val const&, Nui::val const&)
                                         {
                                             resized();
                                         },
                                         std::placeholders::_1,
                                         std::placeholders::_2
                                     )
                                 );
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
            padding = rowsLayer["offsetTop"].as<double>() - widgetSpace;
            return true;
        }

        /**
         * @brief Takes the font and the bytes per row of the editor settings @p options.
         */
        void applyOptions(Persistence::EditorOptions const& options)
        {
            auto style = view["style"];
            style.call<void>("setProperty", std::string{"--hex-view-font-size"}, fmt::format("{}px", options.fontSize));
            style.set("fontFamily", options.fontFamily);
            fixedBytesPerRow = bytesPerRowOf(options.hexBytesPerRow);
        }

        void resized()
        {
            if (!isSet(view) || !measure())
                return;
            const auto wanted = fixedBytesPerRow.value_or(
                TextDocument::bytesPerRowFor(view["clientWidth"].as<double>() / characterWidth)
            );
            if (wanted != bytesPerRow.value())
            {
                bytesPerRow = wanted;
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
            TextDocument::HexMarks const& marks
        )
        {
            auto markup = TextDocument::formatHexRowMarkup(bytes, row, perRow, marks);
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
         * @brief Shows the rows in sight: their bytes, the cursor, the selection, and the view as high as all rows.
         */
        void render()
        {
            auto const* const document = store->find(id);
            if (document == nullptr || !isSet(view) || rowHeight <= 0.0)
                return;
            const auto bytes = Documents::hexBytesOf(*document);
            const auto perRow = bytesPerRow.value();
            const auto rowCount = TextDocument::hexRowCount(bytes.size(), perRow);
            sizer["style"].set(
                "height", fmt::format("{}px", static_cast<double>(rowCount) * rowHeight + 2.0 * padding + widgetSpace)
            );
            const auto scrolled = std::max(view["scrollTop"].as<double>() - padding - widgetSpace, 0.0);
            const auto first = static_cast<std::size_t>(scrolled / rowHeight);
            const auto inSight =
                static_cast<std::size_t>(std::ceil(view["clientHeight"].as<double>() / rowHeight)) + 1u;
            while (shownRows.size() < inSight)
                shownRows.push_back(makeRow());
            const auto cursor = document->hexCursor.value();
            const TextDocument::HexMarks marks{
                .cursor = cursor,
                .selection = Documents::hexSelectionOf(*document),
                .pane = pane.value(),
                .found = find.found(),
            };
            const auto slots = shownRows.size();
            for (auto row = first; row < first + slots; ++row)
                showRow(shownRows[row % slots], bytes, row, perRow, marks);
        }

        /**
         * @brief Makes as much room above the first row as the open widget is high, so the first rows can come out
         *        from under it. The rows in sight stay where they are, unless the view is at its top.
         */
        void makeRoomForWidgets()
        {
            if (!isSet(view))
                return;
            const auto space = std::max(find.height(), goTo.height());
            if (space == widgetSpace)
                return;
            const auto scrollTop = view["scrollTop"].as<double>();
            const auto moved = space - widgetSpace;
            widgetSpace = space;
            rowsLayer["style"].set("marginTop", fmt::format("{}px", space));
            render();
            if (scrollTop > 0.0)
                view.set("scrollTop", std::max(scrollTop + moved, 0.0));
        }

        /**
         * @brief The top of row @p row from the top of the view's content, in pixels.
         */
        double rowTop(std::size_t row) const
        {
            return padding + widgetSpace + static_cast<double>(row) * rowHeight;
        }

        /**
         * @brief Whether row @p row is wholly in sight, not under an open widget.
         */
        bool rowInSight(std::size_t row) const
        {
            const auto scrollTop = view["scrollTop"].as<double>();
            const auto top = rowTop(row);
            return top >= scrollTop + widgetSpace && top + rowHeight <= scrollTop + view["clientHeight"].as<double>();
        }

        /**
         * @brief Scrolls row @p row into sight where it is not: just so, or with @p center to the middle of what the
         *        open widget leaves free.
         */
        void revealRow(std::size_t row, bool center)
        {
            if (!isSet(view) || rowHeight <= 0.0 || rowInSight(row))
                return;
            const auto top = rowTop(row);
            const auto height = view["clientHeight"].as<double>();
            if (center)
                view.set("scrollTop", top - widgetSpace - (height - widgetSpace - rowHeight) / 2.0);
            else if (top < view["scrollTop"].as<double>() + widgetSpace)
                view.set("scrollTop", top - widgetSpace - padding);
            else
                view.set("scrollTop", top + rowHeight + padding - height);
        }

        /**
         * @brief Scrolls the cursor's row into sight where it is not.
         */
        void revealCursor()
        {
            auto const* const document = store->find(id);
            if (document == nullptr)
                return;
            revealRow(document->hexCursor.value() / static_cast<std::size_t>(bytesPerRow.value()), false);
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

        /**
         * @brief Puts the cursor at @p offset, or with @p extend moves it there keeping the selection's start, the
         *        cursor's byte when there was no selection.
         */
        void moveCursorTo(Documents::Document const& document, std::size_t offset, bool extend)
        {
            if (!extend)
                return moveCursor(offset);
            const auto anchor = document.hexAnchor.value().value_or(document.hexCursor.value());
            store->selectHexBytes(id, anchor, offset);
            render();
            revealCursor();
            render();
        }

        /**
         * @brief Selects the bytes of @p range with the cursor in @p rangePane. A range out of sight comes to the
         *        middle of the view, with its end too where it fits.
         */
        void showSelected(TextDocument::HexRange range, TextDocument::HexPane rangePane)
        {
            pane = rangePane;
            Nui::globalEventContext.executeActiveEventsImmediately();
            store->selectHexBytes(id, range.begin, range.end - 1u);
            render();
            const auto perRow = static_cast<std::size_t>(bytesPerRow.value());
            const auto firstRow = range.begin / perRow;
            const auto lastRow = (range.end - 1u) / perRow;
            revealRow(firstRow, true);
            const auto free = view["clientHeight"].as<double>() - widgetSpace;
            if (static_cast<double>(lastRow - firstRow + 1u) * rowHeight <= free)
                revealRow(lastRow, false);
            render();
        }

        void openFind()
        {
            goTo.close();
            find.open();
        }

        void openGoTo()
        {
            find.close();
            goTo.open();
        }

        /**
         * @brief Goes to the next match, with @p back to the previous one. Go to offset closes, giving the focus to
         *        the view; find may open, taking it.
         */
        void findAgain(bool back)
        {
            if (goTo.isOpen().value())
            {
                goTo.close();
                focus();
            }
            if (back)
                return find.previous();
            find.next();
        }

        /**
         * @brief Handles the editor's keys, in the view and in the fields of its widgets: Ctrl+S, Ctrl+Shift+S, Ctrl+F,
         *        Ctrl+G, F3 and Shift+F3. False for other keys.
         */
        bool editorKey(Nui::WebApi::KeyboardEvent const& event)
        {
            const auto key = event.key();
            const auto control = macOs ? event.metaKey() : event.ctrlKey();
            const auto plainControl = control && !event.shiftKey() && !event.altKey();
            if (plainControl && (key == "s" || key == "S"))
                onSave();
            else if (control && event.shiftKey() && !event.altKey() && (key == "s" || key == "S"))
                onSaveAs();
            else if (plainControl && (key == "f" || key == "F"))
                openFind();
            else if (plainControl && (key == "g" || key == "G"))
                openGoTo();
            else if (key == "F3")
                findAgain(event.shiftKey());
            else
                return false;
            event.preventDefault();
            return true;
        }

        /**
         * @brief Closes the open widget on Escape in the view. False for other keys and while none is open.
         */
        bool closeKey(Nui::WebApi::KeyboardEvent const& event)
        {
            if (event.key() != "Escape" || (!find.isOpen().value() && !goTo.isOpen().value()))
                return false;
            find.close();
            goTo.close();
            event.preventDefault();
            return true;
        }

        /**
         * @brief What screen readers hear about the cursor: its offset, its byte, its pane and the selection's length.
         *        Nothing for a cursor past the bytes, which the store never leaves.
         */
        std::optional<std::string> announcement(Documents::Document const& document) const
        {
            const auto bytes = Documents::hexBytesOf(document);
            const auto column = language->get(
                "documentEditor", pane.value() == TextDocument::HexPane::Bytes ? "hexColumnBytes" : "hexColumnAscii"
            );
            if (bytes.empty())
                return fmt::format(fmt::runtime(language->get("documentEditor", "hexAnnounceEmpty")), column);
            const auto cursor = document.hexCursor.value();
            assert(cursor < bytes.size());
            if (cursor >= bytes.size())
                return std::nullopt;
            const auto offset = TextDocument::describeOffset(cursor);
            const auto byte = TextDocument::describeByte(static_cast<unsigned char>(bytes[cursor]));
            const auto selection = Documents::hexSelectionOf(document);
            if (!selection)
                return fmt::format(fmt::runtime(language->get("documentEditor", "hexAnnounce")), offset, byte, column);
            const auto length = selection->end - selection->begin;
            if (length == 1u)
            {
                return fmt::format(
                    fmt::runtime(language->get("documentEditor", "hexAnnounceSelectionOne")), offset, byte, column
                );
            }
            return fmt::format(
                fmt::runtime(language->get("documentEditor", "hexAnnounceSelection")), offset, byte, column, length
            );
        }

        /**
         * @brief Announces the cursor once the current task ends.
         */
        void queueAnnouncement()
        {
            if (announcePending || !isSet(announceCallback))
                return;
            announcePending = true;
            Nui::val::global("queueMicrotask")(announceCallback);
        }

        /**
         * @brief Puts where the cursor is into the view's description and gives it, nothing for a cursor past the
         *        bytes.
         */
        std::optional<std::string> describe()
        {
            auto const* const document = store->find(id);
            if (document == nullptr || !isSet(position))
                return std::nullopt;
            auto text = announcement(*document);
            if (text && position["textContent"].as<std::string>() != *text)
                position.set("textContent", *text);
            return text;
        }

        /**
         * @brief Tells screen readers where the cursor went, while the view has the focus and they did not hear it
         *        yet. Out of the focus only the description follows, read when the view takes it.
         */
        void announce()
        {
            const auto text = describe();
            if (!text || *text == spoken || !isSet(announcer) ||
                !Nui::val::global("document")["activeElement"].strictlyEquals(view))
                return;
            spoken = *text;
            announcer.set("textContent", *text);
        }

        /**
         * @brief Taking the focus reads the view's description with the cursor, so the live region starts over.
         *        Emptying it is not read.
         */
        void focused()
        {
            const auto text = describe();
            if (!text || !isSet(announcer))
                return;
            spoken = *text;
            announcer.set("textContent", std::string{});
        }

        /**
         * @brief Moves the cursor to the other pane on Tab and Shift+Tab. False for other keys and where the key leaves
         *        the view.
         */
        bool tabKey(Nui::WebApi::KeyboardEvent const& event)
        {
            if (event.key() != "Tab" || event.ctrlKey() || event.metaKey() || event.altKey())
                return false;
            const auto next = TextDocument::hexPaneAfterTab(pane.value(), event.shiftKey());
            if (!next)
                return false;
            event.preventDefault();
            pane = *next;
            Nui::globalEventContext.executeActiveEventsImmediately();
            render();
            return true;
        }

        /**
         * @brief Copies the selection, or the cursor's byte without one, as the cursor's pane shows the bytes.
         */
        void copy(Documents::Document const& document)
        {
            const auto bytes = Documents::hexBytesOf(document);
            const auto cursor = document.hexCursor.value();
            assert(bytes.empty() || cursor < bytes.size());
            if (cursor >= bytes.size())
                return;
            const auto selection = Documents::hexSelectionOf(document);
            const auto copied = selection ? bytes.substr(selection->begin, selection->end - selection->begin)
                                          : bytes.substr(cursor, 1u);
            const auto text = pane.value() == TextDocument::HexPane::Bytes ? TextDocument::formatHexCopy(copied)
                                                                           : TextDocument::formatTextCopy(copied);
            Nui::val::global("navigator")["clipboard"]
                .call<Nui::val>("writeText", text)
                .call<void>("then", copiedCallback, copyFailedCallback);
        }

        void keyDown(Nui::WebApi::KeyboardEvent const& event)
        {
            const auto key = event.key();
            const auto control = macOs ? event.metaKey() : event.ctrlKey();
            auto const* const document = store->find(id);
            if (document == nullptr || editorKey(event) || closeKey(event) || tabKey(event))
                return;
            if (control && (key == "c" || key == "C"))
            {
                event.preventDefault();
                return copy(*document);
            }
            const auto byteCount = Documents::hexBytesOf(*document).size();
            if (control && (key == "a" || key == "A"))
            {
                event.preventDefault();
                if (byteCount != 0u)
                    store->selectHexBytes(id, 0u, byteCount - 1u);
                return;
            }
            const auto move = moveOf(key, control);
            if (!move)
                return;
            event.preventDefault();
            moveCursorTo(
                *document,
                TextDocument::movedHexCursor(
                    document->hexCursor.value(), byteCount, bytesPerRow.value(), *move, pageRows()
                ),
                event.shiftKey()
            );
        }

        /**
         * @brief The byte of @p bytePane nearest to the point (@p x, @p y) of the viewport, a point above or below
         *        the view taken at its edge. Nothing without bytes.
         */
        std::optional<std::size_t> byteAt(double x, double y, TextDocument::HexPane bytePane)
        {
            auto const* const document = store->find(id);
            const auto shown = std::ranges::find_if(
                shownRows,
                [](ShownRow const& row)
                {
                    return row.start.has_value();
                }
            );
            if (document == nullptr || shown == shownRows.end() || rowHeight <= 0.0 || characterWidth <= 0.0)
                return std::nullopt;
            const auto byteCount = Documents::hexBytesOf(*document).size();
            const auto firstByte =
                (bytePane == TextDocument::HexPane::Bytes ? shown->hexPane : shown->asciiPane)["firstElementChild"];
            if (byteCount == 0u || !isSet(firstByte))
                return std::nullopt;
            const auto perRow = bytesPerRow.value();
            const auto left = firstByte.call<Nui::val>("getBoundingClientRect")["left"].as<double>();
            const auto column = TextDocument::hexColumnAt((x - left) / characterWidth, bytePane, perRow);
            const auto viewTop = view.call<Nui::val>("getBoundingClientRect")["top"].as<double>();
            const auto inView = std::clamp(y, viewTop, viewTop + view["clientHeight"].as<double>() - 1.0);
            const auto layerTop = rowsLayer.call<Nui::val>("getBoundingClientRect")["top"].as<double>();
            const auto rowCount = TextDocument::hexRowCount(byteCount, perRow);
            const auto row =
                std::min(static_cast<std::size_t>(std::max(inView - layerTop, 0.0) / rowHeight), rowCount - 1u);
            return std::min(row * static_cast<std::size_t>(perRow) + column, byteCount - 1u);
        }

        /**
         * @brief With the main button on a byte: puts the cursor there and starts a drag that selects, with Shift
         *        selects up to it. The pane pressed in becomes the cursor's.
         */
        void pointerDown(Nui::val const& event)
        {
            if (event["button"].as<int>() != 0)
                return;
            const auto pressedPane = paneOf(event["target"]);
            auto const* const document = store->find(id);
            if (!pressedPane || document == nullptr)
                return;
            const auto byte = byteAt(event["clientX"].as<double>(), event["clientY"].as<double>(), *pressedPane);
            if (!byte)
                return;
            pane = *pressedPane;
            Nui::globalEventContext.executeActiveEventsImmediately();
            const auto extend = event["shiftKey"].as<bool>();
            dragAnchor = extend ? document->hexAnchor.value().value_or(document->hexCursor.value()) : *byte;
            moveCursorTo(*document, *byte, extend);
            view.call<void>("setPointerCapture", event["pointerId"]);
        }

        /**
         * @brief Selects from the drag's start to the byte nearest to the pointer.
         */
        void extendDrag()
        {
            auto const* const document = store->find(id);
            if (!dragAnchor || document == nullptr)
                return;
            const auto byte = byteAt(pointerX, pointerY, pane.value());
            // A press that has not left its byte is a click.
            if (!byte || (*byte == *dragAnchor && !document->hexAnchor.value()))
                return;
            store->selectHexBytes(id, *dragAnchor, *byte);
        }

        /**
         * @brief Selects on to the pointer and scrolls the selected row wholly into sight.
         */
        void extendDragInSight()
        {
            extendDrag();
            revealCursor();
            render();
        }

        void pointerMove(Nui::val const& event)
        {
            if (!dragAnchor)
                return;
            // The main button went up while another one is held: pointerup comes only with the last one.
            if ((event["buttons"].as<int>() & 1) == 0)
                return endDrag();
            pointerX = event["clientX"].as<double>();
            pointerY = event["clientY"].as<double>();
            extendDragInSight();
            if (!frame)
                autoScroll();
        }

        /**
         * @brief Scrolls one step towards the pointer while a drag is above or below the view, selects on, and asks
         *        for the next step while the view moved.
         */
        void autoScroll()
        {
            if (!dragAnchor || !isSet(view))
                return;
            const auto top = view.call<Nui::val>("getBoundingClientRect")["top"].as<double>();
            const auto bottom = top + view["clientHeight"].as<double>();
            double step = 0.0;
            if (pointerY < top)
                step = -autoScrollStep(top - pointerY, rowHeight);
            else if (pointerY > bottom)
                step = autoScrollStep(pointerY - bottom, rowHeight);
            if (step == 0.0)
                return;
            const auto before = view["scrollTop"].as<double>();
            view.set("scrollTop", before + step);
            // At the top or the end there is nothing left to scroll, the next move starts again.
            if (view["scrollTop"].as<double>() == before)
                return;
            render();
            extendDragInSight();
            frame = Nui::val::global("requestAnimationFrame")(frameCallback).as<int>();
        }

        void endDrag()
        {
            dragAnchor.reset();
            if (frame)
                Nui::val::global("cancelAnimationFrame")(*frame);
            frame.reset();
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

    HexView::HexView(
        Documents::DocumentStore* store,
        Ids::DocumentId id,
        std::function<void()> onSave,
        std::function<void()> onSaveAs
    )
        : impl_{std::make_unique<Implementation>(store, std::move(id), std::move(onSave), std::move(onSaveAs))}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(HexView);

    void HexView::show()
    {
        impl_->resized();
        impl_->makeRoomForWidgets();
        impl_->revealCursor();
        impl_->render();
        impl_->focus();
    }

    void HexView::focus()
    {
        impl_->focus();
    }

    void HexView::openFind()
    {
        impl_->openFind();
    }

    void HexView::openGoTo()
    {
        impl_->openGoTo();
    }

    Nui::Observed<bool> const& HexView::findOpen() const
    {
        return impl_->find.isOpen();
    }

    Nui::ElementRenderer HexView::operator()(Documents::Document const& document)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        const auto positionId = fmt::format("hex-position-{}", impl_->id.value());
        const auto keysId = fmt::format("hex-keys-{}", impl_->id.value());
        // clang-format off
        return div{
            class_ = "hex-view-frame",
            "hidden"_prop = observe(document.mode).generate([](TextDocument::DocumentMode mode) {
                return mode != TextDocument::DocumentMode::Hex;
            }),
        }(div{
            class_ = observe(impl_->bytesPerRow).generate([](TextDocument::BytesPerRow perRow) {
                return perRow == TextDocument::BytesPerRow::Sixteen ? "hex-view hex-view-sixteen" : "hex-view";
            }),
            TEST_ID("document-hex")
            TEST_ATTRIBUTE("bytes-per-row", observe(impl_->bytesPerRow).generate([](TextDocument::BytesPerRow perRow) {
                return std::to_string(static_cast<int>(perRow));
            }))
            TEST_ATTRIBUTE("cursor", document.hexCursor)
            TEST_ATTRIBUTE("selection", observe(document.hexCursor, document.hexAnchor, document.hexBytesChanges).generate([&document]() {
                const auto selection = Documents::hexSelectionOf(document);
                if (!selection)
                    return std::string{"none"};
                return fmt::format("{}-{}", selection->begin, selection->end);
            }))
            TEST_ATTRIBUTE("copies", impl_->copies)
            TEST_ATTRIBUTE("pane", observe(impl_->pane).generate([](TextDocument::HexPane pane) {
                return pane == TextDocument::HexPane::Bytes ? "bytes" : "ascii";
            }))
            tabIndex = 0,
            "role"_attr = "application",
            "aria-label"_attr = language->get("documentEditor", "hexView"),
            "aria-describedby"_attr = fmt::format("{} {}", positionId, keysId),
            "focus"_event = [this]() {
                impl_->focused();
            },
            onScroll = [this]() {
                impl_->render();
                // The wheel moved other bytes under a held drag.
                impl_->extendDrag();
            },
            onKeyDown = [this](Nui::WebApi::KeyboardEvent event) {
                impl_->keyDown(event);
            },
            "pointerdown"_event = [this](Nui::val event) {
                impl_->pointerDown(event);
            },
            "pointermove"_event = [this](Nui::val event) {
                impl_->pointerMove(event);
            },
            "pointerup"_event = [this]() {
                impl_->endDrag();
            },
            "lostpointercapture"_event = [this]() {
                impl_->endDrag();
            },
            "pointercancel"_event = [this]() {
                impl_->endDrag();
            },
            reference.onMaterialize([this, &document](Nui::val element) {
                impl_->attach(std::move(element), document);
            }),
        }(), div{
            class_ = "hex-view-hidden",
            TEST_ID("hex-announcement")
            "aria-live"_attr = "polite",
            "aria-atomic"_attr = "true",
            reference.onMaterialize([this](Nui::val element) {
                impl_->announcer = std::move(element);
            }),
        }(), div{
            class_ = "hex-view-hidden",
            TEST_ID("hex-position")
            id = positionId,
            reference.onMaterialize([this](Nui::val element) {
                impl_->position = std::move(element);
            }),
        }(), div{
            class_ = "hex-view-hidden",
            TEST_ID("hex-keys")
            id = keysId,
        }(language->get("documentEditor", "hexViewKeys")), impl_->find(document), impl_->goTo());
        // clang-format on
    }
}
