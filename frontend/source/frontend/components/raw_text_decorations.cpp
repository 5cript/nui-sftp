#include <frontend/components/document_bottom_bar.hpp>
#include <frontend/components/raw_text_decorations.hpp>
#include <frontend/monaco_glue.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>
#include <nui/frontend/utility/functions.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Components
{
    namespace
    {
        using MonacoGlue::codeEditorUtility;

        /** @brief How many lines above and below the shown ones get markers too, so a short scroll needs none. */
        constexpr std::size_t marginLines = 30u;
        /** @brief How many columns left and right of the shown ones get markers too. */
        constexpr std::size_t marginColumns = 40u;

        /**
         * @brief The line ranges the editor shows, ascending, folded lines left out.
         */
        std::vector<TextDocument::LineRange> visibleLinesOf(Nui::val const& editor)
        {
            const auto ranges = editor.call<Nui::val>("getVisibleRanges");
            const auto count = ranges["length"].as<std::size_t>();
            std::vector<TextDocument::LineRange> lines;
            lines.reserve(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                lines.push_back(
                    TextDocument::LineRange{
                        .first = ranges[index]["startLineNumber"].as<std::size_t>(),
                        .last = ranges[index]["endLineNumber"].as<std::size_t>(),
                    }
                );
            }
            return lines;
        }

        /**
         * @brief The columns the editor may show, from its horizontal scroll position and its width.
         */
        TextDocument::ColumnRange visibleColumnsOf(Nui::val const& editor)
        {
            const auto metrics = codeEditorUtility().call<Nui::val>("viewMetrics", editor);
            const auto renderedColumns = metrics["renderedColumns"].as<double>();
            return TextDocument::visibleColumnsOf(
                metrics["scrollLeft"].as<double>(),
                metrics["width"].as<double>(),
                metrics["characterWidth"].as<double>(),
                renderedColumns < 0.0 ? std::nullopt : std::optional{static_cast<std::size_t>(renderedColumns)}
            );
        }

        std::string endingClassOf(TextDocument::EndingMarker const& marker)
        {
            std::string className{"raw-text-ending"};
            if (marker.ending == TextDocument::LineEnding::Cr)
                className += " raw-text-ending-cr";
            if (marker.ambiguous)
                className += " raw-text-ending-ambiguous";
            return className;
        }

        std::string endingHoverOf(TextDocument::EndingMarker const& marker, TextDocument::LineEnding defaultEnding)
        {
            if (marker.ambiguous)
                return language->get("documentEditor", "endingAmbiguousHover");
            if (marker.ending == TextDocument::LineEnding::Cr)
                return language->get("documentEditor", "endingCrHover");
            return fmt::format(
                fmt::runtime(language->get("documentEditor", "endingDiffersHover")),
                lineEndingName(marker.ending).value(),
                lineEndingName(defaultEnding).value()
            );
        }

        Nui::val endingsOf(std::vector<TextDocument::EndingMarker> const& markers, TextDocument::LineEnding defaultEnding)
        {
            auto result = Nui::val::array();
            for (auto const& marker : markers)
            {
                auto ending = Nui::val::object();
                ending.set("line", marker.line);
                // markersFor marks no line without an ending.
                ending.set("label", lineEndingName(marker.ending).value());
                ending.set("className", endingClassOf(marker));
                ending.set("hover", endingHoverOf(marker, defaultEnding));
                result.call<void>("push", ending);
            }
            return result;
        }

        Nui::val escapesOf(std::vector<TextDocument::EscapeMarker> const& markers)
        {
            const auto hover = language->get("documentEditor", "escapedByteHover");
            auto result = Nui::val::array();
            for (auto const& marker : markers)
            {
                const auto byte = fmt::format("{:02X}", marker.byte);
                auto escape = Nui::val::object();
                escape.set("line", marker.line);
                escape.set("column", marker.column);
                escape.set("label", byte);
                escape.set("hover", fmt::format(fmt::runtime(hover), byte));
                result.call<void>("push", escape);
            }
            return result;
        }
    }

    RawTextDecorations::RawTextDecorations(Nui::val editor, Documents::Document const& document)
        : editor_{std::move(editor)}
        , collection_{editor_.call<Nui::val>("createDecorationsCollection")}
        , document_{&document}
        , endingListener_{Nui::smartListen(
              document.lineEnding,
              [this](TextDocument::LineEnding)
              {
                  refresh();
              }
          )}
        , changeListener_{Nui::smartListen(
              document.rawTextChanges,
              [this](std::uint64_t)
              {
                  refresh();
              }
          )}
    {
        subscription_ = codeEditorUtility().call<Nui::val>(
            "onShownLinesChange",
            editor_,
            Nui::bind(
                [this](Nui::val const& onlyScrolled)
                {
                    if (onlyScrolled.as<bool>())
                        return scrolled();
                    refresh();
                },
                std::placeholders::_1
            )
        );
        refresh();
    }

    RawTextDecorations::~RawTextDecorations()
    {
        subscription_.call<void>("dispose");
        collection_.call<void>("clear");
    }

    void RawTextDecorations::scrolled()
    {
        if (window_ && TextDocument::covers(*window_, visibleLinesOf(editor_), visibleColumnsOf(editor_)))
            return;
        refresh();
    }

    void RawTextDecorations::refresh()
    {
        window_.reset();
        if (!document_->rawText)
            return collection_.call<void>("clear");
        auto const& model = document_->rawText->model().handle();
        auto const& lines = document_->rawText->lines();
        const auto window = TextDocument::markerWindowFor(
            visibleLinesOf(editor_),
            visibleColumnsOf(editor_),
            model.call<std::size_t>("getLineCount"),
            marginLines,
            marginColumns
        );

        std::vector<std::string> texts;
        std::vector<std::size_t> numbers;
        for (auto const& range : window.lines)
        {
            for (auto line = range.first; line <= range.last; ++line)
            {
                texts.push_back(model.call<std::string>("getLineContent", line));
                numbers.push_back(line);
            }
        }
        std::vector<TextDocument::ShownLine> shown;
        shown.reserve(texts.size());
        for (std::size_t index = 0; index < texts.size(); ++index)
            shown.push_back(TextDocument::ShownLine{.number = numbers[index], .text = texts[index]});

        // Lost endings describe other lines than the text's: no ending markers then.
        const auto endings = lines.tracking() ? lines.endings() : std::span<TextDocument::LineEnding const>{};
        const auto markers = TextDocument::markersFor(
            shown, endings, lines.defaultEnding(), document_->rawTextFacts.value().ambiguousLines, window.columns
        );
        codeEditorUtility().call<void>(
            "setRawTextMarkers",
            editor_,
            collection_,
            endingsOf(markers.endings, lines.defaultEnding()),
            escapesOf(markers.escapes)
        );
        if (!window.lines.empty())
            window_ = window;
    }
}
