#pragma once

#include <persistence/state/state.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace Test
{
    namespace
    {
        bool namesEditorOptions(std::vector<std::string> const& missing)
        {
            return std::ranges::any_of(
                missing,
                [](std::string const& name)
                {
                    return name.contains("editorOptions");
                }
            );
        }
    }

    TEST(EditorOptionsTests, DefaultsAreThoseOfTheEditorBeforeTheSettings)
    {
        const Persistence::EditorOptions options{};

        EXPECT_EQ(options.fontFamily, "Inconsolata, Hack, JetBrains Mono, Terminus, Fixed, monospace");
        EXPECT_EQ(options.fontSize, 14);
        EXPECT_EQ(options.tabSize, 4);
        EXPECT_TRUE(options.insertSpaces);
        EXPECT_FALSE(options.wordWrap);
        EXPECT_EQ(options.renderWhitespace, Persistence::EditorWhitespace::Selection);
        EXPECT_EQ(options.sizeLimitMebibytes, 10);
        EXPECT_EQ(Persistence::editorSizeLimitOf(options), 10u * 1024u * 1024u);
        EXPECT_EQ(options.defaultLineEnding, Persistence::EditorLineEnding::Lf);
        EXPECT_EQ(options.hexBytesPerRow, Persistence::HexBytesPerRow::Automatic);
    }

    TEST(EditorOptionsTests, AConfigWithoutThemGetsTheDefaultsSilently)
    {
        auto state = nlohmann::json{{"uiOptions", nlohmann::json(Persistence::UiOptions{})}}.get<Persistence::State>();

        EXPECT_EQ(nlohmann::json(state.editorOptions), nlohmann::json(Persistence::EditorOptions{}));
        EXPECT_FALSE(namesEditorOptions(state.collectMissingMembers(state)));
    }

    TEST(EditorOptionsTests, MissingFieldsGetTheirDefaultsAndTheOthersAreKept)
    {
        auto state = nlohmann::json{
            {"editorOptions", {{"fontSize", 20}, {"wordWrap", true}, {"hexBytesPerRow", "Eight"}}}
        }.get<Persistence::State>();

        EXPECT_EQ(state.editorOptions.fontSize, 20);
        EXPECT_TRUE(state.editorOptions.wordWrap);
        EXPECT_EQ(state.editorOptions.hexBytesPerRow, Persistence::HexBytesPerRow::Eight);
        EXPECT_EQ(state.editorOptions.tabSize, Persistence::EditorOptions{}.tabSize);
        EXPECT_EQ(state.editorOptions.fontFamily, Persistence::EditorOptions{}.fontFamily);
        EXPECT_EQ(state.editorOptions.sizeLimitMebibytes, Persistence::EditorOptions{}.sizeLimitMebibytes);
        EXPECT_TRUE(namesEditorOptions(state.collectMissingMembers(state)));
    }

    TEST(EditorOptionsTests, EveryFieldIsWrittenBackAndReadsBackTheSame)
    {
        Persistence::State state{};
        state.editorOptions = Persistence::EditorOptions{
            .fontFamily = "monospace",
            .fontSize = 18,
            .tabSize = 2,
            .insertSpaces = false,
            .wordWrap = true,
            .renderWhitespace = Persistence::EditorWhitespace::All,
            .sizeLimitMebibytes = 3,
            .defaultLineEnding = Persistence::EditorLineEnding::CrLf,
            .hexBytesPerRow = Persistence::HexBytesPerRow::Sixteen,
        };

        const auto written = nlohmann::json(state);
        const auto reread = written.get<Persistence::State>();

        EXPECT_EQ(
            written.at("editorOptions"),
            (nlohmann::json{
                {"fontFamily", "monospace"},
                {"fontSize", 18},
                {"tabSize", 2},
                {"insertSpaces", false},
                {"wordWrap", true},
                {"renderWhitespace", "All"},
                {"sizeLimitMebibytes", 3},
                {"defaultLineEnding", "CrLf"},
                {"hexBytesPerRow", "Sixteen"},
            })
        );
        EXPECT_EQ(nlohmann::json(reread), written);
    }

    TEST(EditorOptionsTests, APartialConfigIsWrittenBackWithEveryField)
    {
        const auto state = nlohmann::json{{"editorOptions", {{"tabSize", 8}}}}.get<Persistence::State>();

        auto expected = nlohmann::json(Persistence::EditorOptions{});
        expected["tabSize"] = 8;
        EXPECT_EQ(nlohmann::json(state).at("editorOptions"), expected);
    }

    TEST(EditorOptionsTests, TheSizeLimitStaysWithinWhatTheSettingsOffer)
    {
        Persistence::EditorOptions options{};

        options.sizeLimitMebibytes = 0;
        EXPECT_EQ(Persistence::editorSizeLimitOf(options), 1024u * 1024u);
        options.sizeLimitMebibytes = -5;
        EXPECT_EQ(Persistence::editorSizeLimitOf(options), 1024u * 1024u);
        options.sizeLimitMebibytes = Persistence::maximumEditorSizeLimitMebibytes + 1;
        EXPECT_EQ(
            Persistence::editorSizeLimitOf(options),
            static_cast<std::uint64_t>(Persistence::maximumEditorSizeLimitMebibytes) * 1024u * 1024u
        );
    }
}
