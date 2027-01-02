#pragma once

#include "sample_texts.hpp"

#include <text_document/line_endings.hpp>
#include <text_document/terminator_table.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <ranges>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace TextDocument::Test
{
    namespace
    {
        /**
         * @brief CRLF and CR as LF, as Monaco inserts text into a model with LF breaks.
         */
        std::string withLfBreaks(std::string text)
        {
            for (auto index = text.find('\r'); index != std::string::npos; index = text.find('\r', index))
                text.replace(index, index + 1u < text.size() && text[index + 1u] == '\n' ? 2u : 1u, "\n");
            return text;
        }

        /**
         * @brief The oracle: the text with LF breaks and each line's ending as a string, edited without a table.
         */
        struct OracleDocument
        {
            std::string text;
            std::vector<std::string> endings;

            static OracleDocument parse(std::string_view bytes)
            {
                OracleDocument document;
                const std::regex lineBreak{"\r\n|\r|\n"};
                const std::string original{bytes};
                std::size_t start = 0;
                for (
                    auto match = std::sregex_iterator{original.begin(), original.end(), lineBreak};
                    match != std::sregex_iterator{};
                    ++match
                )
                {
                    document.text += original.substr(start, match->position() - start) + "\n";
                    document.endings.push_back(match->str());
                    start = match->position() + match->length();
                }
                document.text += original.substr(start);
                document.endings.emplace_back();
                return document;
            }

            std::vector<std::string> lines() const
            {
                std::vector<std::string> result;
                for (std::size_t start = 0; start <= text.size();)
                {
                    const auto lineFeed = std::min(text.find('\n', start), text.size());
                    result.push_back(text.substr(start, lineFeed - start));
                    start = lineFeed + 1u;
                }
                return result;
            }

            std::string bytes() const
            {
                std::string result;
                const auto all = lines();
                for (std::size_t index = 0; index < all.size(); ++index)
                    result += all[index] + endings[index];
                return result;
            }

            /**
             * @brief Replaces the ranges [from, to) of the text, given in ascending order. A range whose text has as
             *        many line breaks as the range keeps their endings in order. Otherwise line breaks inside the
             *        range lose their endings and line breaks of the inserted text get @p ending.
             */
            void replace(
                std::span<std::pair<std::size_t, std::size_t> const> ranges,
                std::span<std::string const> texts,
                std::string const& ending
            )
            {
                std::string result;
                std::vector<std::string> kept;
                std::size_t position = 0;
                std::size_t separator = 0;
                const auto keep = [&](std::size_t to)
                {
                    for (; position < to; ++position)
                    {
                        if (text[position] == '\n')
                            kept.push_back(endings[separator++]);
                        result += text[position];
                    }
                };
                for (std::size_t index = 0; index < ranges.size(); ++index)
                {
                    keep(ranges[index].first);
                    const auto removed = static_cast<std::size_t>(
                        std::count(text.begin() + ranges[index].first, text.begin() + ranges[index].second, '\n')
                    );
                    const auto inserted = withLfBreaks(texts[index]);
                    const auto insertedCount = static_cast<std::size_t>(std::ranges::count(inserted, '\n'));
                    const auto removedBegin = endings.begin() + static_cast<std::ptrdiff_t>(separator);
                    if (removed == insertedCount)
                        kept.insert(kept.end(), removedBegin, removedBegin + static_cast<std::ptrdiff_t>(removed));
                    else
                        kept.insert(kept.end(), insertedCount, ending);
                    separator += removed;
                    result += inserted;
                    position = ranges[index].second;
                }
                keep(text.size());
                kept.push_back(endings.back());
                text = std::move(result);
                endings = std::move(kept);
            }
        };

        std::string endingText(LineEnding ending)
        {
            constexpr std::string_view texts[] = {"", "\n", "\r\n", "\r"};
            return std::string{texts[static_cast<std::size_t>(ending)]};
        }

        /**
         * @brief A Monaco model in miniature: LF-only text, a version id per edit, changes in the event's form.
         */
        struct FakeModel
        {
            struct Edit
            {
                std::size_t from;
                std::size_t to;
                std::string text;
            };

            std::string text;
            std::uint64_t version{1};
            std::vector<std::string> inserted{};
            std::vector<ContentChange> changes{};

            /**
             * @brief Applies non-overlapping edits given as offsets, and fills changes like Monaco's event does.
             */
            void apply(std::vector<Edit> edits)
            {
                std::ranges::sort(edits, std::less{}, &Edit::from);
                inserted.clear();
                changes.clear();
                std::size_t line = 1;
                std::size_t lineStart = 0;
                std::size_t scanned = 0;
                const auto reach = [&](std::size_t offset)
                {
                    for (; scanned < offset; ++scanned)
                    {
                        if (text[scanned] == '\n')
                        {
                            ++line;
                            lineStart = scanned + 1u;
                        }
                    }
                };
                for (auto const& edit : edits)
                {
                    inserted.push_back(withLfBreaks(edit.text));
                    reach(edit.from);
                    const auto startLine = line;
                    const auto startColumn = edit.from - lineStart + 1u;
                    reach(edit.to);
                    changes.push_back(
                        ContentChange{.startLine = startLine, .startColumn = startColumn, .endLine = line, .text = {}}
                    );
                }
                for (std::size_t index = 0; index < edits.size(); ++index)
                    changes[index].text = inserted[index];
                std::ranges::reverse(changes);
                for (std::size_t index = edits.size(); index > 0u; --index)
                    text.replace(
                        edits[index - 1u].from, edits[index - 1u].to - edits[index - 1u].from, inserted[index - 1u]
                    );
                ++version;
            }

            std::size_t offset(std::size_t line, std::size_t column) const
            {
                std::size_t start = 0;
                for (std::size_t current = 1; current < line; ++current)
                    start = text.find('\n', start) + 1u;
                return start + column - 1u;
            }
        };

        struct Step
        {
            std::string name;
            std::vector<FakeModel::Edit> edits;
        };

        std::vector<FakeModel::Edit>
        replaceAll(FakeModel const& model, std::string const& pattern, std::string const& with)
        {
            std::vector<FakeModel::Edit> edits;
            const std::regex expression{pattern};
            for (
                auto match = std::sregex_iterator{model.text.begin(), model.text.end(), expression};
                match != std::sregex_iterator{};
                ++match
            )
            {
                const auto from = static_cast<std::size_t>(match->position());
                edits.push_back({from, from + static_cast<std::size_t>(match->length()), with});
            }
            return edits;
        }

        /**
         * @brief Typing, joining, splitting, pasting and replace alls, each made from the model as it is before it.
         */
        std::optional<Step> editingStep(std::size_t number, FakeModel const& model, OracleDocument const& document)
        {
            const auto lineTexts = document.lines();
            const auto lines = lineTexts.size();
            const auto at = [&model](std::size_t line, std::size_t column)
            {
                return model.offset(line, column);
            };
            const auto columnIn = [&lineTexts](std::size_t line)
            {
                return lineTexts[line - 1u].empty() ? 1u : 2u;
            };
            const auto join = [&at, &lineTexts](std::size_t line)
            {
                return FakeModel::Edit{at(line - 1u, lineTexts[line - 2u].size() + 1u), at(line, 1u), ""};
            };
            switch (number)
            {
                case 0:
                {
                    const auto line = lines > 1u ? 2u : 1u;
                    return Step{"type in a line", {{at(line, columnIn(line)), at(line, columnIn(line)), "XY"}}};
                }
                case 1:
                    for (std::size_t index = 0; index + 2u < lines; ++index)
                    {
                        if (document.endings[index] != document.endings[index + 1u])
                            return Step{"join lines with different endings", {join(index + 2u)}};
                    }
                    if (lines > 1u)
                        return Step{"join two lines", {join(2u)}};
                    return std::nullopt;
                case 2:
                {
                    const auto line = std::min<std::size_t>(3u, lines);
                    return Step{"split a line", {{at(line, columnIn(line)), at(line, columnIn(line)), "\n"}}};
                }
                case 3:
                    return Step{"paste multi-line", {{0u, 0u, "P1\r\nP2\rP3\n"}}};
                case 4:
                    return Step{"replace all o with 0", replaceAll(model, "o", "0")};
                case 5:
                    return Step{"replace all e\\n with E (joins)", replaceAll(model, "e\n", "E")};
                case 6:
                    return Step{"replace all XY|0 with <\\n> (splits)", replaceAll(model, "XY|0", "<\n>")};
                case 7:
                    if (lines > 1u)
                        return Step{"join the last line", {join(lines)}};
                    return std::nullopt;
                default:
                    return std::nullopt;
            }
        }

        LineEnding majorityEnding(std::span<LineEnding const> endings)
        {
            return std::ranges::count(endings, LineEnding::CrLf) > std::ranges::count(endings, LineEnding::Lf)
                ? LineEnding::CrLf
                : LineEnding::Lf;
        }

        std::string bytesOf(FakeModel const& model, TerminatorTable const& table)
        {
            return joinLines(model.text, table.endings()).value_or("<line count mismatch>");
        }

        /**
         * @brief Runs steps on a model with a table and on the oracle, then undoes, redoes and undoes all of them.
         */
        void expectStepsMatchTheOracle(
            std::string_view bytes,
            std::string_view label,
            std::size_t stepCount,
            std::optional<Step> (*makeStep)(std::size_t, FakeModel const&, OracleDocument const&)
        )
        {
            auto split = splitLines(bytes);
            const auto defaultEnding = majorityEnding(split.endings);
            FakeModel model{.text = split.text};
            TerminatorTable table{std::move(split.endings), defaultEnding, model.version};
            auto document = OracleDocument::parse(bytes);

            std::vector<std::uint64_t> versions{model.version};
            std::vector<std::string> modelTexts{model.text};
            std::vector<std::string> expected{std::string{bytes}};
            for (std::size_t number = 0; number < stepCount; ++number)
            {
                const auto step = makeStep(number, model, document);
                if (!step)
                    continue;
                ASSERT_EQ(model.text, document.text) << label << ": " << step->name;
                auto ordered = step->edits;
                std::ranges::sort(ordered, std::less{}, &FakeModel::Edit::from);
                std::vector<std::pair<std::size_t, std::size_t>> ranges;
                std::vector<std::string> texts;
                for (auto const& edit : ordered)
                {
                    ranges.emplace_back(edit.from, edit.to);
                    texts.push_back(edit.text);
                }
                document.replace(ranges, texts, endingText(defaultEnding));
                model.apply(step->edits);
                ASSERT_TRUE(table.edit(model.changes, model.version)) << label << ": " << step->name;
                EXPECT_EQ(bytesOf(model, table), document.bytes()) << label << ": " << step->name;
                versions.push_back(model.version);
                modelTexts.push_back(model.text);
                expected.push_back(document.bytes());
            }

            for (auto index = versions.size() - 1u; index > 0u; --index)
            {
                ASSERT_TRUE(table.undo(versions[index - 1u])) << label;
                model.text = modelTexts[index - 1u];
                EXPECT_EQ(bytesOf(model, table), expected[index - 1u]) << label << ": undo to step " << index - 1u;
            }
            ASSERT_TRUE(table.redo(versions.back())) << label;
            model.text = modelTexts.back();
            EXPECT_EQ(bytesOf(model, table), expected.back()) << label << ": redo all";
            ASSERT_TRUE(table.undo(versions.front())) << label;
            model.text = modelTexts.front();
            EXPECT_EQ(bytesOf(model, table), bytes) << label << ": undo all again";
        }

        /**
         * @brief 3,000 lines with random endings, about a third of them ending in "e", most holding an "o".
         */
        std::string manyLines()
        {
            std::mt19937 generator{2520u};
            constexpr std::string_view endings[] = {"\n", "\r\n", "\r"};
            std::string text;
            for (int line = 0; line < 3000; ++line)
            {
                text += "line " + std::to_string(line) + (generator() % 4u == 0u ? "" : " two") +
                    (generator() % 3u == 0u ? " here" : " x");
                text += line == 2999 ? "" : endings[generator() % 3u];
            }
            return text;
        }
    }

    TEST(TerminatorTableTests, EditingStepsMatchTheOracle)
    {
        for (auto const& [name, bytes] : sampleTexts())
            expectStepsMatchTheOracle(bytes, name, 8u, editingStep);
    }

    TEST(TerminatorTableTests, ReplaceAllWithThousandsOfChangesMatchesTheOracle)
    {
        const auto text = manyLines();
        ASSERT_GE(std::ranges::count(text, 'o'), 1000);
        expectStepsMatchTheOracle(
            text,
            "many lines",
            3u,
            [](std::size_t number, FakeModel const& model, OracleDocument const&)
            {
                constexpr std::pair<std::string_view, std::string_view> replacements[] = {
                    {"o", "0"},
                    {"e\n", "E"},
                    {"x|0", "<\n>"},
                };
                return std::optional<Step>{Step{
                    "replace all",
                    replaceAll(model, std::string{replacements[number].first}, std::string{replacements[number].second})
                }};
            }
        );
    }

    TEST(TerminatorTableTests, AnEditAfterUndoDropsWhatCouldBeRedone)
    {
        TerminatorTable table{{LineEnding::Cr, LineEnding::None}, LineEnding::Lf, 1u};
        const ContentChange split{.startLine = 2u, .startColumn = 1u, .endLine = 2u, .text = "\n"};
        ASSERT_TRUE(table.edit({&split, 1u}, 2u));
        ASSERT_TRUE(table.edit({&split, 1u}, 3u));
        ASSERT_TRUE(table.undo(2u));
        ASSERT_TRUE(table.edit({&split, 1u}, 4u));
        EXPECT_EQ(table.redo(3u).error(), TableError::UnknownVersion);
        ASSERT_TRUE(table.undo(1u));
        EXPECT_EQ(table.endings().size(), 2u);
        ASSERT_TRUE(table.redo(4u));
        EXPECT_EQ(table.lineCount(), 4u);
    }

    TEST(TerminatorTableTests, RedoKeepsTheEndingAnEditInserted)
    {
        TerminatorTable table{{LineEnding::None}, LineEnding::CrLf, 1u};
        const ContentChange split{.startLine = 1u, .startColumn = 1u, .endLine = 1u, .text = "\n"};
        ASSERT_TRUE(table.edit({&split, 1u}, 2u));
        ASSERT_TRUE(table.undo(1u));
        table.defaultEnding(LineEnding::Cr);
        ASSERT_TRUE(table.redo(2u));
        EXPECT_EQ(table.endings()[0], LineEnding::CrLf);
        ASSERT_TRUE(table.edit({&split, 1u}, 3u));
        EXPECT_EQ(table.endings()[0], LineEnding::Cr);
    }

    TEST(TerminatorTableTests, ChangesStartingOnOneLineApplyInColumnOrder)
    {
        TerminatorTable table{
            {LineEnding::Lf, LineEnding::Cr, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}, LineEnding::CrLf, 1u
        };
        const std::vector<ContentChange> changes = {
            {.startLine = 2u, .startColumn = 7u, .endLine = 4u, .text = ""},
            {.startLine = 2u, .startColumn = 3u, .endLine = 2u, .text = "\n"},
        };
        ASSERT_TRUE(table.edit(changes, 2u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(), std::vector{LineEnding::Lf, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}
            )
        );
        ASSERT_TRUE(table.undo(1u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(),
                std::vector{LineEnding::Lf, LineEnding::Cr, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}
            )
        );
    }

    TEST(TerminatorTableTests, AnInsertTouchingAReplaceAtItsStartIsAcceptedInMonacosOrder)
    {
        TerminatorTable table{
            {LineEnding::Lf, LineEnding::Cr, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}, LineEnding::CrLf, 1u
        };
        const std::vector<ContentChange> changes = {
            {.startLine = 2u, .startColumn = 1u, .endLine = 4u, .text = ""},
            {.startLine = 2u, .startColumn = 1u, .endLine = 2u, .text = "\n"},
        };
        ASSERT_TRUE(table.edit(changes, 2u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(), std::vector{LineEnding::Lf, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}
            )
        );
        ASSERT_TRUE(table.undo(1u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(),
                std::vector{LineEnding::Lf, LineEnding::Cr, LineEnding::CrLf, LineEnding::Cr, LineEnding::None}
            )
        );
    }

    TEST(TerminatorTableTests, RefusedChangesAndVersionsLeaveTheTableAsItWas)
    {
        TerminatorTable table{{LineEnding::Cr, LineEnding::CrLf, LineEnding::None}, LineEnding::Lf, 7u};
        const std::vector<LineEnding> before{table.endings().begin(), table.endings().end()};
        const std::vector<std::vector<ContentChange>> refused = {
            {{.startLine = 0u, .startColumn = 1u, .endLine = 1u, .text = ""}},
            {{.startLine = 3u, .startColumn = 1u, .endLine = 4u, .text = ""}},
            {{.startLine = 2u, .startColumn = 1u, .endLine = 1u, .text = ""}},
            {{.startLine = 1u, .startColumn = 1u, .endLine = 3u, .text = ""},
                {.startLine = 2u, .startColumn = 1u, .endLine = 2u, .text = "\n"}},
        };
        for (auto const& changes : refused)
            EXPECT_EQ(table.edit(changes, 8u).error(), TableError::InvalidChange);
        EXPECT_EQ(table.undo(6u).error(), TableError::UnknownVersion);
        EXPECT_EQ(table.redo(8u).error(), TableError::UnknownVersion);
        EXPECT_TRUE(std::ranges::equal(table.endings(), before));
        EXPECT_EQ(table.version(), 7u);
    }

    TEST(TerminatorTableTests, LoneCrBeforeAnEmptyLfLineIsAmbiguous)
    {
        const TerminatorTable table{
            {LineEnding::CrLf,
                LineEnding::Cr,
                LineEnding::Lf,
                LineEnding::Cr,
                LineEnding::Lf,
                LineEnding::Cr,
                LineEnding::None},
            LineEnding::Lf,
            1u
        };
        const std::vector<std::string> text{"a", "b", "c", "d", "", "x", ""};
        const auto lines = table.ambiguousLines(
            [&text](std::size_t line)
            {
                return text[line - 1u].empty();
            }
        );
        EXPECT_EQ(lines, (std::vector<std::size_t>{4u}));
    }

    TEST(TerminatorTableTests, AChangeWithAsManyLineBreaksAsItReplacesKeepsTheirEndings)
    {
        // Three lines in uppercase, as one change from line 1 to line 4: the endings stay where they were.
        TerminatorTable table{{LineEnding::CrLf, LineEnding::Cr, LineEnding::Lf, LineEnding::None}, LineEnding::Lf, 1u};
        const ContentChange upper{.startLine = 1u, .startColumn = 1u, .endLine = 4u, .text = "A\nB\nC\nD"};
        ASSERT_TRUE(table.edit({&upper, 1u}, 2u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(), std::vector{LineEnding::CrLf, LineEnding::Cr, LineEnding::Lf, LineEnding::None}
            )
        );
    }

    TEST(TerminatorTableTests, AChangeWithFewerLineBreaksGivesTheRestTheDefaultEnding)
    {
        TerminatorTable table{{LineEnding::CrLf, LineEnding::Cr, LineEnding::Lf, LineEnding::None}, LineEnding::Lf, 1u};
        const ContentChange joined{.startLine = 1u, .startColumn = 1u, .endLine = 4u, .text = "A\nB\nCD"};
        ASSERT_TRUE(table.edit({&joined, 1u}, 2u));
        EXPECT_TRUE(std::ranges::equal(table.endings(), std::vector{LineEnding::Lf, LineEnding::Lf, LineEnding::None}));
        ASSERT_TRUE(table.undo(1u));
        EXPECT_TRUE(
            std::ranges::equal(
                table.endings(), std::vector{LineEnding::CrLf, LineEnding::Cr, LineEnding::Lf, LineEnding::None}
            )
        );
    }

    TEST(TerminatorTableTests, OneChangeSpanningThousandsOfLinesKeepsTheEndingsAroundIt)
    {
        const auto bytes = manyLines();
        auto split = splitLines(bytes);
        FakeModel model{.text = split.text};
        TerminatorTable table{split.endings, LineEnding::Lf, model.version};
        const auto edits = replaceAll(model, "e\n", "E");
        ASSERT_GE(edits.size(), 900u);

        auto collapsed = model.text.substr(edits.front().from, edits.back().to - edits.front().from);
        for (auto const& edit : edits | std::views::reverse)
            collapsed.replace(edit.from - edits.front().from, edit.to - edit.from, edit.text);
        model.apply({{edits.front().from, edits.back().to, collapsed}});
        ASSERT_TRUE(table.edit(model.changes, model.version));

        const auto firstLine = model.changes.front().startLine;
        const auto linesAfter = split.endings.size() - model.changes.front().endLine;
        EXPECT_EQ(table.lineCount(), static_cast<std::size_t>(std::ranges::count(model.text, '\n')) + 1u);
        EXPECT_TRUE(
            std::ranges::equal(table.endings().first(firstLine - 1u), std::span{split.endings}.first(firstLine - 1u))
        );
        EXPECT_TRUE(std::ranges::equal(table.endings().last(linesAfter), std::span{split.endings}.last(linesAfter)));
        ASSERT_TRUE(table.undo(1u));
        EXPECT_TRUE(std::ranges::equal(table.endings(), split.endings));
    }
}
