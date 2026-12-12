#include <frontend/components/document_bottom_bar.hpp>
#include <frontend/components/raw_text_decorations.hpp>
#include <frontend/monaco_glue.hpp>
#include <text_document/raw_text_markers.hpp>
#include <utility/language.hpp>

#include <fmt/format.h>
#include <nui/frontend/utility/functions.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Components
{
    namespace
    {
        using MonacoGlue::codeEditorUtility;

        /** @brief How many lines above and below the shown ones get markers too, for a short scroll. */
        constexpr std::size_t marginLines = 30u;

        /**
         * @brief The first and the last line (from 1) of the editor's visible ranges, nothing while none is visible.
         */
        std::optional<std::pair<std::size_t, std::size_t>> visibleLinesOf(Nui::val const& editor)
        {
            const auto ranges = editor.call<Nui::val>("getVisibleRanges");
            const auto count = ranges["length"].as<std::size_t>();
            if (count == 0u)
                return std::nullopt;
            auto first = ranges[0]["startLineNumber"].as<std::size_t>();
            auto last = ranges[0]["endLineNumber"].as<std::size_t>();
            for (std::size_t index = 1; index < count; ++index)
            {
                first = std::min(first, ranges[index]["startLineNumber"].as<std::size_t>());
                last = std::max(last, ranges[index]["endLineNumber"].as<std::size_t>());
            }
            return std::pair{first, last};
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

        Nui::val endingsOf(std::vector<TextDocument::EndingMarker> const& markers)
        {
            auto result = Nui::val::array();
            for (auto const& marker : markers)
            {
                auto ending = Nui::val::object();
                ending.set("line", marker.line);
                ending.set("label", lineEndingName(marker.ending).value_or(std::string{}));
                ending.set("className", endingClassOf(marker));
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
    {
        subscription_ = codeEditorUtility().call<Nui::val>(
            "onShownLinesChange",
            editor_,
            Nui::bind(
                [this]()
                {
                    refresh();
                }
            )
        );
        refresh();
    }

    RawTextDecorations::~RawTextDecorations()
    {
        subscription_.call<void>("dispose");
        collection_.call<void>("clear");
    }

    void RawTextDecorations::refresh()
    {
        const auto visible = visibleLinesOf(editor_);
        if (!document_->rawText || !visible)
            return collection_.call<void>("clear");
        auto const& model = document_->rawText->model().handle();
        auto const& lines = document_->rawText->lines();
        const auto lineCount = model.call<std::size_t>("getLineCount");
        const auto first = visible->first > marginLines ? visible->first - marginLines : 1u;
        const auto last = std::min(visible->second + marginLines, lineCount);

        std::vector<std::string> texts;
        texts.reserve(last >= first ? last - first + 1u : 0u);
        for (auto line = first; line <= last; ++line)
            texts.push_back(model.call<std::string>("getLineContent", line));
        std::vector<TextDocument::ShownLine> shown;
        shown.reserve(texts.size());
        for (std::size_t index = 0; index < texts.size(); ++index)
            shown.push_back(TextDocument::ShownLine{.number = first + index, .text = texts[index]});

        const auto markers = TextDocument::markersFor(
            shown, lines.endings(), lines.defaultEnding(), document_->rawTextFacts.value().ambiguousLines
        );
        codeEditorUtility().call<void>(
            "setRawTextMarkers", editor_, collection_, endingsOf(markers.endings), escapesOf(markers.escapes)
        );
    }
}
