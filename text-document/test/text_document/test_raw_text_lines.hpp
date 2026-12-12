#pragma once

#include <text_document/escape_codec.hpp>
#include <text_document/line_endings.hpp>
#include <text_document/raw_text_lines.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        using enum LineEnding;

        /**
         * @brief A Raw text model's lines and endings for @p bytes, at version 1, LF for new lines.
         */
        RawTextLines rawTextOf(std::string_view bytes)
        {
            const auto decoded = decodeEscaped(bytes);
            auto split = splitLines(decoded.text);
            return RawTextLines{split.text, std::move(split.endings), Lf, 1u};
        }

        std::vector<LineEnding> endingsOf(RawTextLines const& lines)
        {
            return {lines.endings().begin(), lines.endings().end()};
        }

        std::vector<std::size_t> escapesOf(RawTextLines const& lines)
        {
            return {lines.escapeOffsets().begin(), lines.escapeOffsets().end()};
        }

        /**
         * @brief The escape of @p byte in UTF-8.
         */
        std::string rawEscapeOf(unsigned char byte)
        {
            return decodeEscaped(std::string(1u, static_cast<char>(byte))).text;
        }
    }

    TEST(RawTextLinesTests, EnterAndTypingKeepTheEndingsOfOtherLines)
    {
        auto lines = rawTextOf("a\r\nb\rc");

        // Enter after "a": the line break goes in front of the CRLF, which stays with the new empty line.
        ASSERT_TRUE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "\n"}},
                .version = 2,
                .lineCount = 4},
            {}
        ));
        EXPECT_EQ(endingsOf(lines), (std::vector{Lf, CrLf, Cr, None}));

        ASSERT_TRUE(lines.accept(
            {.changes = {{.startLine = 3, .startColumn = 2, .endLine = 3, .rangeOffset = 4, .text = "x"}},
                .version = 3,
                .lineCount = 4},
            {}
        ));
        EXPECT_EQ(endingsOf(lines), (std::vector{Lf, CrLf, Cr, None}));
    }

    TEST(RawTextLinesTests, UndoAndRedoGiveBackTheExactEndings)
    {
        auto lines = rawTextOf("a\r\nb\rc\n");

        // Joins all lines: "a\nb\nc\n" from line 1 column 2 to line 4 column 1 becomes "".
        const ModelChangeEvent join{
            .changes =
                {{.startLine = 1, .startColumn = 2, .endLine = 4, .rangeOffset = 1, .rangeLength = 5, .text = ""}},
            .version = 2,
            .lineCount = 1,
        };
        ASSERT_TRUE(lines.accept(join, {}));
        EXPECT_EQ(endingsOf(lines), (std::vector{None}));

        // The undo event's change inserts the lines again; the table takes the recorded endings, not the default.
        const ModelChangeEvent undo{
            .changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "\nb\nc\n"}},
            .kind = ChangeKind::Undo,
            .version = 1,
            .lineCount = 4,
        };
        ASSERT_TRUE(lines.accept(undo, {}));
        EXPECT_EQ(endingsOf(lines), (std::vector{CrLf, Cr, Lf, None}));

        ASSERT_TRUE(
            lines.accept({.changes = join.changes, .kind = ChangeKind::Redo, .version = 2, .lineCount = 1}, {})
        );
        EXPECT_EQ(endingsOf(lines), (std::vector{None}));
    }

    TEST(RawTextLinesTests, AMergedReplaceAllKeepsTheEndingsBetweenItsMatches)
    {
        constexpr std::size_t lineCount = 1'200;
        std::string bytes;
        std::string modelText;
        std::vector<LineEnding> expected;
        for (std::size_t line = 0; line < lineCount; ++line)
        {
            const auto crLf = line % 3u == 0u;
            bytes += crLf ? "x\r\n" : "x\n";
            expected.push_back(crLf ? CrLf : Lf);
        }
        expected.push_back(None);
        auto lines = rawTextOf(bytes);

        // Replace all "x" with "y": one operation per line, which Monaco merges into one change over all of them.
        std::vector<EditOperation> operations;
        std::string merged;
        for (std::size_t line = 1; line <= lineCount; ++line)
        {
            operations.push_back({.startLine = line, .startColumn = 1, .endLine = line, .text = "y"});
            merged += line == lineCount ? "y" : "y\n";
        }
        const ModelChangeEvent event{
            .changes =
                {{.startLine = 1,
                    .startColumn = 1,
                    .endLine = lineCount,
                    .rangeOffset = 0,
                    .rangeLength = 2u * lineCount - 1u,
                    .text = merged}},
            .version = 2,
            .lineCount = lineCount + 1u,
        };
        ASSERT_TRUE(lines.accept(event, operations));
        EXPECT_EQ(endingsOf(lines), expected);
    }

    TEST(RawTextLinesTests, LineBreaksInMergedOperationsGetTheDefaultEndingEach)
    {
        constexpr std::size_t lineCount = 1'000;
        std::string bytes;
        for (std::size_t line = 0; line < lineCount; ++line)
            bytes += "x\r\n";
        auto lines = rawTextOf(bytes);

        // Each "x" becomes two lines; CRLF, CR and LF in the operations' texts are one line break each.
        std::vector<EditOperation> operations;
        const std::vector<std::string> breaks{"\r\n", "\r", "\n"};
        for (std::size_t line = 1; line <= lineCount; ++line)
            operations.push_back(
                {.startLine = line, .startColumn = 1, .endLine = line, .text = "y" + breaks[line % 3u] + "z"}
            );
        const ModelChangeEvent event{
            .changes = {{.startLine = 1, .startColumn = 1, .endLine = lineCount, .text = "merged"}},
            .version = 2,
            .lineCount = 2u * lineCount + 1u,
        };
        ASSERT_TRUE(lines.accept(event, operations));
        std::vector<LineEnding> expected;
        for (std::size_t line = 0; line < lineCount; ++line)
        {
            expected.push_back(Lf);
            expected.push_back(CrLf);
        }
        expected.push_back(None);
        EXPECT_EQ(endingsOf(lines), expected);
    }

    TEST(RawTextLinesTests, OperationsAreOnlyTakenForAMergedEdit)
    {
        auto lines = rawTextOf("a\r\nb");

        // An edit with as many changes as operations: the event's changes are the edit. Taken, this operation would
        // put the new line break in front of the last line instead.
        const std::vector<EditOperation> operations{{.startLine = 2, .startColumn = 1, .endLine = 2, .text = "\n"}};
        ASSERT_TRUE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "\n"}},
                .version = 2,
                .lineCount = 3},
            operations
        ));
        EXPECT_EQ(endingsOf(lines), (std::vector{Lf, CrLf, None}));
    }

    TEST(RawTextLinesTests, EscapesAreCountedThroughEditsAndUndo)
    {
        // An emoji is two UTF-16 code units: the escape after it is at offset 2, not at its byte offset 4.
        auto lines = rawTextOf("\xF0\x9F\x98\x80\xE9\n\xE8\xFF");
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{2u, 4u, 5u}));

        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1, .startColumn = 3, .endLine = 1, .rangeOffset = 2, .rangeLength = 1, .text = ""}},
                .version = 2,
                .lineCount = 2},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{3u, 4u}));

        // A paste with an escape and an emoji in front of the other two, which move but stay.
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1,
                        .startColumn = 1,
                        .endLine = 1,
                        .rangeOffset = 0,
                        .text = "\xF0\x9F\x98\x80" + rawEscapeOf(0xA0)}},
                .version = 3,
                .lineCount = 2},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{2u, 6u, 7u}));

        // Deleting the second line takes its two escapes: "\n" + E8 + FF from offset 5 on, after "😀A0😀".
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1, .startColumn = 6, .endLine = 2, .rangeOffset = 5, .rangeLength = 3, .text = ""}},
                .version = 4,
                .lineCount = 1},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{2u}));

        // Undoing that puts the line back with its escapes.
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1,
                        .startColumn = 6,
                        .endLine = 1,
                        .rangeOffset = 5,
                        .text = "\n" + rawEscapeOf(0xE8) + rawEscapeOf(0xFF)}},
                .kind = ChangeKind::Undo,
                .version = 3,
                .lineCount = 2},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{2u, 6u, 7u}));
    }

    TEST(RawTextLinesTests, SeveralChangesInOneEventMoveTheEscapesBetweenThem)
    {
        // Escapes at offsets 1, 3 and 5 of "a·b·c·" (· an escape).
        auto lines = rawTextOf(
            "a\xE9"
            "b\xE9"
            "c\xE9"
        );
        ASSERT_EQ(lines.escapedCount(), 3u);

        // Replace all "b·" with "" and insert "xx" at the start, in one event and in no particular order.
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1, .startColumn = 3, .endLine = 1, .rangeOffset = 2, .rangeLength = 2, .text = ""},
                        {.startLine = 1, .startColumn = 1, .endLine = 1, .rangeOffset = 0, .text = "xx"}},
                .version = 2,
                .lineCount = 1},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{3u, 5u}));

        // The escape now at offset 3 ("xxa·c·") goes; deleting at its old offset 1 would hit "x".
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1, .startColumn = 4, .endLine = 1, .rangeOffset = 3, .rangeLength = 1, .text = ""}},
                .version = 3,
                .lineCount = 1},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{4u}));
    }

    TEST(RawTextLinesTests, TwoInsertsAtOneOffsetKeepTheOrderTheyWereMadeIn)
    {
        auto lines = rawTextOf("z");

        // "ab" was inserted first, then an escape at the same place: Monaco lists the later one first.
        ASSERT_TRUE(lines.accept(
            {.changes =
                    {{.startLine = 1, .startColumn = 1, .endLine = 1, .rangeOffset = 0, .text = rawEscapeOf(0xE9)},
                        {.startLine = 1, .startColumn = 1, .endLine = 1, .rangeOffset = 0, .text = "ab"}},
                .version = 2,
                .lineCount = 1},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{2u}));
    }

    TEST(RawTextLinesTests, AMergedEditIsUndoneAndRedoneWithItsEndings)
    {
        constexpr std::size_t lineCount = 1'000;
        std::string bytes;
        for (std::size_t line = 0; line < lineCount; ++line)
            bytes += line % 2u == 0u ? "x\xE9\r\n" : "x\xE9\r";
        auto lines = rawTextOf(bytes);
        const auto original = endingsOf(lines);
        ASSERT_EQ(lines.escapedCount(), lineCount);

        // Replace all "x" with "y\n": every line gets one more, the escapes between the matches move along.
        std::vector<EditOperation> operations;
        std::string merged;
        for (std::size_t line = 1; line <= lineCount; ++line)
        {
            operations.push_back({.startLine = line, .startColumn = 1, .endLine = line, .text = "y\n"});
            merged += "y\n" + rawEscapeOf(0xE9) + (line == lineCount ? "" : "\n");
        }
        // From "x" on line 1 to "x" on the last line: three code units per line but the last.
        const ModelChange change{
            .startLine = 1,
            .startColumn = 1,
            .endLine = lineCount,
            .rangeOffset = 0,
            .rangeLength = 3u * lineCount - 2u,
            .text = merged.substr(0, merged.size() - rawEscapeOf(0xE9).size()),
        };
        ASSERT_TRUE(lines.accept({.changes = {change}, .version = 2, .lineCount = 2u * lineCount + 1u}, operations));
        EXPECT_EQ(lines.escapedCount(), lineCount);
        EXPECT_EQ(lines.escapeOffsets()[1], 6u);
        EXPECT_EQ(lines.endings()[0], Lf);
        EXPECT_EQ(lines.endings()[1], CrLf);
        EXPECT_EQ(lines.endings()[3], Cr);

        // The undo's own change is merged as well; the table replays its record instead.
        ASSERT_TRUE(lines.accept({.kind = ChangeKind::Undo, .version = 1, .lineCount = lineCount + 1u}, {}));
        EXPECT_EQ(endingsOf(lines), original);
        ASSERT_TRUE(lines.accept({.kind = ChangeKind::Redo, .version = 2, .lineCount = 2u * lineCount + 1u}, {}));
        EXPECT_EQ(lines.endings()[1], CrLf);
        EXPECT_EQ(lines.endings()[3], Cr);
    }

    TEST(RawTextLinesTests, EndingCountsFollowTheLines)
    {
        auto lines = rawTextOf("a\r\nb\rc\nd\r\ne");
        const auto counts = lines.endingCounts();
        EXPECT_EQ(counts.lf, 1u);
        EXPECT_EQ(counts.crLf, 2u);
        EXPECT_EQ(counts.cr, 1u);

        lines.defaultEnding(CrLf);
        ASSERT_TRUE(lines.accept(
            {.changes = {{.startLine = 5, .startColumn = 2, .endLine = 5, .rangeOffset = 9, .text = "\n"}},
                .version = 2,
                .lineCount = 6},
            {}
        ));
        EXPECT_EQ(lines.endingCounts().crLf, 3u);
    }

    TEST(RawTextLinesTests, AnEventThatDoesNotFitLosesTheEndingsForGood)
    {
        auto lines = rawTextOf("a\nb");

        // Monaco says the model has three lines, the change adds none.
        EXPECT_FALSE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "x"}},
                .version = 2,
                .lineCount = 3},
            {}
        ));
        EXPECT_FALSE(lines.tracking());

        EXPECT_FALSE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "x"}},
                .version = 3,
                .lineCount = 2},
            {}
        ));
    }

    TEST(RawTextLinesTests, EscapesAreFollowedAfterTheEndingsAreLost)
    {
        auto lines = rawTextOf("a\xE9\nb");
        ASSERT_FALSE(lines.accept({.kind = ChangeKind::Undo, .version = 7, .lineCount = 2}, {}));

        ASSERT_FALSE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 1, .endLine = 1, .rangeOffset = 0, .text = rawEscapeOf(0xFF)}},
                .version = 2,
                .lineCount = 2},
            {}
        ));
        EXPECT_EQ(escapesOf(lines), (std::vector<std::size_t>{0u, 2u}));
    }

    TEST(RawTextLinesTests, AnUndoToTheWrongLineCountLosesTheEndings)
    {
        auto lines = rawTextOf("a\nb");
        ASSERT_TRUE(lines.accept(
            {.changes = {{.startLine = 1, .startColumn = 2, .endLine = 1, .rangeOffset = 1, .text = "\n"}},
                .version = 2,
                .lineCount = 3},
            {}
        ));
        EXPECT_FALSE(lines.accept({.kind = ChangeKind::Undo, .version = 1, .lineCount = 3}, {}));
        EXPECT_FALSE(lines.tracking());
    }

    TEST(RawTextLinesTests, ALineBreakChangeAndEndingsOfTheWrongCountNeverFit)
    {
        auto changed = rawTextOf("a\nb");
        EXPECT_FALSE(changed.accept(
            {.changes = {{.startLine = 1, .startColumn = 1, .endLine = 2, .rangeLength = 3, .text = "a\r\nb"}},
                .kind = ChangeKind::LineBreakChange,
                .version = 2,
                .lineCount = 2},
            {}
        ));

        const RawTextLines mismatched{"a\nb", {None}, Lf, 1u};
        EXPECT_FALSE(mismatched.tracking());
    }

    TEST(RawTextLinesTests, UndoToAnUnknownVersionAndFlushLoseTheEndings)
    {
        auto undone = rawTextOf("a\nb");
        EXPECT_FALSE(undone.accept({.kind = ChangeKind::Undo, .version = 7, .lineCount = 2}, {}));
        EXPECT_FALSE(undone.tracking());

        auto flushed = rawTextOf("a\nb");
        EXPECT_FALSE(flushed.accept({.kind = ChangeKind::Flush, .version = 2, .lineCount = 2}, {}));
        EXPECT_FALSE(flushed.tracking());
    }

    TEST(RawTextLinesTests, IsEscapeCoversTheEscapeRangeOnly)
    {
        EXPECT_FALSE(isEscape(0xF77Fu));
        EXPECT_TRUE(isEscape(firstEscape));
        EXPECT_TRUE(isEscape(lastEscape));
        EXPECT_FALSE(isEscape(0xF800u));
    }

    TEST(RawTextLinesTests, TextGivesEveryLineTheEndingOfNewLinesAndHasNoneForALoneCr)
    {
        EXPECT_EQ(textEndingFor(LineEnding::Lf), LineEnding::Lf);
        EXPECT_EQ(textEndingFor(LineEnding::CrLf), LineEnding::CrLf);
        EXPECT_EQ(textEndingFor(LineEnding::Cr), std::nullopt);
    }

    TEST(RawTextLinesTests, TheLinesWithAnotherEndingAreCounted)
    {
        const EndingCounts counts{.lf = 19, .crLf = 4, .cr = 1};

        EXPECT_EQ(endingsOtherThan(counts, LineEnding::Lf), 5u);
        EXPECT_EQ(endingsOtherThan(counts, LineEnding::CrLf), 20u);
        EXPECT_EQ(endingsOtherThan(counts, LineEnding::Cr), 23u);
        EXPECT_EQ(endingsOtherThan(EndingCounts{.lf = 3}, LineEnding::Lf), 0u);
    }
}

