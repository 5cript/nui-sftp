#pragma once

#include <text_document/escape_codec.hpp>
#include <text_document/line_endings.hpp>
#include <text_document/raw_text_markers.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <limits>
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

        constexpr ColumnRange allColumns{.first = 1, .last = std::numeric_limits<std::size_t>::max()};
    }

    TEST(RawTextMarkersTests, LinesWhoseEndingIsNotTheEndingOfNewLinesGetAMarker)
    {
        const std::vector<LineEnding> endings{Lf, CrLf, Lf, Cr, None};
        const std::vector<ShownLine> shown{{1, "a"}, {2, "b"}, {3, "c"}, {4, "d"}, {5, "e"}};

        const auto markers = markersFor(shown, endings, Lf, {}, allColumns);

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

        const auto markers = markersFor(shown, endings, CrLf, {}, allColumns);

        EXPECT_EQ(markers.endings, (std::vector<EndingMarker>{{.line = 1, .ending = Lf}}));
    }

    TEST(RawTextMarkersTests, ALoneCrBeforeAnEmptyLineIsMarkedEvenAsTheEndingOfNewLines)
    {
        const std::vector<LineEnding> endings{Cr, Lf, Cr, None};
        const std::vector<std::size_t> ambiguous{1};
        const std::vector<ShownLine> shown{{1, "a"}, {2, ""}, {3, "b"}, {4, "c"}};

        const auto markers = markersFor(shown, endings, Cr, ambiguous, allColumns);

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

        const auto markers = markersFor(shown, endings, Lf, ambiguous, allColumns);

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

        const auto markers = markersFor(shown, endings, Lf, {}, allColumns);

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

        const auto markers = markersFor(shown, endings, Lf, {}, allColumns);

        EXPECT_TRUE(markers.endings.empty());
        EXPECT_EQ(markers.escapes, (std::vector<EscapeMarker>{{.line = 3, .column = 1, .byte = 0xE9}}));
    }

    TEST(RawTextMarkersTests, OnlyEscapesInTheColumnsGetMarkers)
    {
        const auto text = shownTextOf("\xE9" "a" "\xE9" "a" "\xE9");
        const std::vector<LineEnding> endings{CrLf, None};
        const std::vector<ShownLine> shown{{1, text}};

        const auto markers = markersFor(shown, endings, Lf, {}, ColumnRange{.first = 2, .last = 4});

        EXPECT_EQ(markers.escapes, (std::vector<EscapeMarker>{{.line = 1, .column = 3, .byte = 0xE9}}));
        EXPECT_EQ(markers.endings, (std::vector<EndingMarker>{{.line = 1, .ending = CrLf}}));
    }

    TEST(RawTextMarkersTests, VisibleColumnsReachFromTheWidestToTheNarrowestColumnWidth)
    {
        EXPECT_EQ(visibleColumnsOf(0.0, 100.0, 10.0, std::nullopt), (ColumnRange{.first = 1, .last = 11}));
        // 300 px are at least 10 columns of 30 px, 400 px at most 40 of 10 px.
        EXPECT_EQ(visibleColumnsOf(300.0, 100.0, 10.0, std::nullopt), (ColumnRange{.first = 11, .last = 41}));
        EXPECT_EQ(visibleColumnsOf(300.0, 100.0, 10.0, 30u), (ColumnRange{.first = 11, .last = 30}));
        EXPECT_EQ(visibleColumnsOf(3000.0, 100.0, 10.0, 50u), (ColumnRange{.first = 50, .last = 50}));
    }

    TEST(RawTextMarkersTests, TheWindowWidensTheOuterVisibleLinesAndTheColumnsWithinTheText)
    {
        const std::vector<LineRange> visible{{.first = 10, .last = 20}, {.first = 500, .last = 510}};

        const auto window = markerWindowFor(visible, ColumnRange{.first = 3, .last = 40}, 515, 30, 10);

        // The lines folded away between the ranges get no markers.
        EXPECT_EQ(window.lines, (std::vector<LineRange>{{.first = 1, .last = 20}, {.first = 500, .last = 515}}));
        EXPECT_EQ(window.columns, (ColumnRange{.first = 1, .last = 50}));
    }

    TEST(RawTextMarkersTests, AWindowWithoutVisibleLinesHasNone)
    {
        EXPECT_TRUE(markerWindowFor({}, ColumnRange{.first = 1, .last = 10}, 100, 30, 10).lines.empty());
        const std::vector<LineRange> pastTheEnd{{.first = 101, .last = 110}};
        EXPECT_TRUE(markerWindowFor(pastTheEnd, ColumnRange{.first = 1, .last = 10}, 100, 30, 10).lines.empty());
    }

    TEST(RawTextMarkersTests, AWindowCoversWhatIsVisibleUntilItScrollsOutOfTheMargins)
    {
        const MarkerWindow window{
            .lines = {{.first = 1, .last = 50}, {.first = 500, .last = 530}},
            .columns = {.first = 1, .last = 100},
        };
        const std::vector<LineRange> inside{{.first = 20, .last = 50}, {.first = 500, .last = 510}};
        const std::vector<LineRange> below{{.first = 30, .last = 60}};
        const std::vector<LineRange> unfolded{{.first = 20, .last = 510}};

        EXPECT_TRUE(covers(window, inside, ColumnRange{.first = 1, .last = 100}));
        EXPECT_FALSE(covers(window, below, ColumnRange{.first = 1, .last = 100}));
        EXPECT_FALSE(covers(window, unfolded, ColumnRange{.first = 1, .last = 100}));
        EXPECT_FALSE(covers(window, inside, ColumnRange{.first = 50, .last = 101}));
    }

    TEST(RawTextMarkersTests, TheCountsShownAreThoseAboveZeroInTheOrderLfCrLfCr)
    {
        EXPECT_EQ(
            shownCounts(EndingCounts{.lf = 0, .crLf = 4, .cr = 1}, Lf),
            (std::vector<ShownCount>{{.ending = CrLf, .count = 4}, {.ending = Cr, .count = 1}})
        );
        EXPECT_EQ(
            shownCounts(EndingCounts{.lf = 2, .crLf = 0, .cr = 0}, CrLf),
            (std::vector<ShownCount>{{.ending = Lf, .count = 2}})
        );
    }

    TEST(RawTextMarkersTests, ATextWithoutLineBreaksShowsTheEndingOfNewLinesWithZero)
    {
        EXPECT_EQ(shownCounts(EndingCounts{}, CrLf), (std::vector<ShownCount>{{.ending = CrLf, .count = 0}}));
    }

    TEST(RawTextMarkersTests, TheNextLineEndIsTheFirstAfterTheCursor)
    {
        const std::vector<std::size_t> lines{3, 7, 12};

        EXPECT_EQ(nextLineEndAfter(lines, 1, true), 3u);
        EXPECT_EQ(nextLineEndAfter(lines, 5, false), 7u);
        EXPECT_EQ(nextLineEndAfter(lines, 7, true), 7u);
        EXPECT_EQ(nextLineEndAfter(lines, 7, false), 12u);
    }

    TEST(RawTextMarkersTests, AfterTheLastLineEndTheFirstComesAgain)
    {
        const std::vector<std::size_t> lines{3, 7, 12};

        EXPECT_EQ(nextLineEndAfter(lines, 12, false), 3u);
        EXPECT_EQ(nextLineEndAfter(lines, 40, true), 3u);
        EXPECT_EQ(nextLineEndAfter(std::vector<std::size_t>{5}, 5, false), 5u);
    }

    TEST(RawTextMarkersTests, WithoutLinesThereIsNoNextLineEnd)
    {
        EXPECT_EQ(nextLineEndAfter({}, 1, true), std::nullopt);
    }
}

