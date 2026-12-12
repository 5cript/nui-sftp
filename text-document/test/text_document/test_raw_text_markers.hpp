#pragma once

#include <text_document/escape_codec.hpp>
#include <text_document/line_endings.hpp>
#include <text_document/raw_text_markers.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        using enum LineEnding;

        /**
         * @brief The escaped text of a single line of @p bytes, as the editor shows it.
         */
        std::string shownTextOf(std::string_view bytes)
        {
            return decodeEscaped(bytes).text;
        }
    }

    TEST(RawTextMarkersTests, LinesWhoseEndingIsNotTheEndingOfNewLinesGetAMarker)
    {
        const std::vector<LineEnding> endings{Lf, CrLf, Lf, Cr, None};
        const std::vector<ShownLine> shown{{1, "a"}, {2, "b"}, {3, "c"}, {4, "d"}, {5, "e"}};

        const auto markers = markersFor(shown, endings, Lf, {});

        EXPECT_EQ(
            markers.endings,
            (std::vector<EndingMarker>{{.line = 2, .ending = CrLf}, {.line = 4, .ending = Cr}})
        );
        EXPECT_TRUE(markers.escapes.empty());
    }

    TEST(RawTextMarkersTests, TheEndingOfNewLinesDecidesWhichEndingsAreMarked)
    {
        const std::vector<LineEnding> endings{Lf, CrLf, CrLf, None};
        const std::vector<ShownLine> shown{{1, ""}, {2, ""}, {3, ""}, {4, ""}};

        const auto markers = markersFor(shown, endings, CrLf, {});

        EXPECT_EQ(markers.endings, (std::vector<EndingMarker>{{.line = 1, .ending = Lf}}));
    }

    TEST(RawTextMarkersTests, ALoneCrBeforeAnEmptyLineIsMarkedEvenAsTheEndingOfNewLines)
    {
        const std::vector<LineEnding> endings{Cr, Lf, Cr, None};
        const std::vector<std::size_t> ambiguous{1};
        const std::vector<ShownLine> shown{{1, "a"}, {2, ""}, {3, "b"}, {4, "c"}};

        const auto markers = markersFor(shown, endings, Cr, ambiguous);

        EXPECT_EQ(
            markers.endings,
            (std::vector<EndingMarker>{{.line = 1, .ending = Cr, .ambiguous = true}, {.line = 2, .ending = Lf}})
        );
    }

    TEST(RawTextMarkersTests, OnlyTheShownLinesGetMarkers)
    {
        const std::vector<LineEnding> endings{CrLf, CrLf, CrLf, CrLf, None};
        const std::vector<std::size_t> ambiguous{};
        const auto third = shownTextOf("caf\xE9");
        const std::vector<ShownLine> shown{{3, third}, {4, "x"}};

        const auto markers = markersFor(shown, endings, Lf, ambiguous);

        EXPECT_EQ(
            markers.endings,
            (std::vector<EndingMarker>{{.line = 3, .ending = CrLf}, {.line = 4, .ending = CrLf}})
        );
        EXPECT_EQ(markers.escapes, (std::vector<EscapeMarker>{{.line = 3, .column = 4, .byte = 0xE9}}));
    }

    TEST(RawTextMarkersTests, EscapesAreAtTheirUtf16ColumnWithTheirByte)
    {
        // An emoji is two UTF-16 code units, an umlaut one.
        const auto text = shownTextOf("\xF0\x9F\x98\x80\xC3\xA4\x80x\xFF");
        const std::vector<LineEnding> endings{None};
        const std::vector<ShownLine> shown{{1, text}};

        const auto markers = markersFor(shown, endings, Lf, {});

        EXPECT_EQ(
            markers.escapes,
            (std::vector<EscapeMarker>{{.line = 1, .column = 4, .byte = 0x80}, {.line = 1, .column = 6, .byte = 0xFF}})
        );
        EXPECT_TRUE(markers.endings.empty());
    }

    TEST(RawTextMarkersTests, ShownLinesPastTheEndingsGetEscapesButNoEndingMarker)
    {
        const std::vector<LineEnding> endings{CrLf, None};
        const auto text = shownTextOf("\xE9");
        const std::vector<ShownLine> shown{{3, text}};

        const auto markers = markersFor(shown, endings, Lf, {});

        EXPECT_TRUE(markers.endings.empty());
        EXPECT_EQ(markers.escapes, (std::vector<EscapeMarker>{{.line = 3, .column = 1, .byte = 0xE9}}));
    }
}
