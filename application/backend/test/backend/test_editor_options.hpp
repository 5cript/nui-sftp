#pragma once

#include <persistence/state/state.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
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
        EXPECT_EQ(options.documentPlacement.anchor, Persistence::DocumentAnchor::Terminal);
        EXPECT_EQ(options.documentPlacement.action, Persistence::DocumentPlacementAction::Tab);
        EXPECT_FALSE(options.nextToLastDocument);
        EXPECT_TRUE(options.documentsToFront);
        EXPECT_TRUE(options.doubleClickOpensText);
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
            .documentPlacement =
                {
                    .anchor = Persistence::DocumentAnchor::CommandSnippets,
                    .action = Persistence::DocumentPlacementAction::SplitBelow,
                },
            .nextToLastDocument = true,
            .documentsToFront = false,
            .doubleClickOpensText = false,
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
                {"documentPlacement", {{"anchor", "CommandSnippets"}, {"action", "SplitBelow"}}},
                {"nextToLastDocument", true},
                {"documentsToFront", false},
                {"doubleClickOpensText", false},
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

    TEST(EditorOptionsTests, APlacementWithoutItsActionKeepsItsAnchor)
    {
        const auto state = nlohmann::json{
            {"editorOptions", {{"documentPlacement", {{"anchor", "OperationQueue"}}}}}
        }.get<Persistence::State>();

        EXPECT_EQ(state.editorOptions.documentPlacement.anchor, Persistence::DocumentAnchor::OperationQueue);
        EXPECT_EQ(state.editorOptions.documentPlacement.action, Persistence::DocumentPlacementAction::Tab);
        EXPECT_TRUE(state.editorOptions.documentsToFront);
    }

    TEST(EditorOptionsTests, ADoubleClickTriesTheEditorUpToTheDetectionWindow)
    {
        Persistence::EditorOptions options{};
        const auto file = [](std::uint64_t size)
        {
            return SharedData::DirectoryEntry{.type = SharedData::FileType::Regular, .size = size};
        };

        EXPECT_TRUE(Persistence::doubleClickTriesEditor(options, file(0u)));
        EXPECT_TRUE(Persistence::doubleClickTriesEditor(options, file(64u * 1024u)));
        EXPECT_FALSE(Persistence::doubleClickTriesEditor(options, file(64u * 1024u + 1u)));

        options.doubleClickOpensText = false;
        EXPECT_FALSE(Persistence::doubleClickTriesEditor(options, file(10u)));
    }

    TEST(EditorOptionsTests, ADoubleClickOnALinkGoesByItsTarget)
    {
        const Persistence::EditorOptions options{};
        const auto linkTo = [](std::shared_ptr<SharedData::DirectoryEntry> target)
        {
            return SharedData::DirectoryEntry{
                .type = SharedData::FileType::Symlink, .size = 20u, .resolvedTarget = std::move(target)
            };
        };
        const auto file = [](std::uint64_t size)
        {
            return std::make_shared<SharedData::DirectoryEntry>(
                SharedData::DirectoryEntry{.type = SharedData::FileType::Regular, .size = size}
            );
        };

        EXPECT_TRUE(Persistence::doubleClickTriesEditor(options, linkTo(file(1024u))));
        EXPECT_FALSE(Persistence::doubleClickTriesEditor(options, linkTo(file(3u * 1024u * 1024u))));
        EXPECT_FALSE(Persistence::doubleClickTriesEditor(options, linkTo(nullptr)));
    }

    TEST(EditorOptionsTests, ADoubleClickOnASpecialFileKeepsTheExternalProgram)
    {
        const Persistence::EditorOptions options{};
        const std::array specialTypes{
            SharedData::FileType::Fifo,
            SharedData::FileType::Socket,
            SharedData::FileType::CharDevice,
            SharedData::FileType::BlockDevice,
            SharedData::FileType::Special,
        };
        for (const auto type : specialTypes)
            EXPECT_FALSE(Persistence::doubleClickTriesEditor(options, SharedData::DirectoryEntry{.type = type}))
                << static_cast<int>(type);
        const SharedData::DirectoryEntry unknown{.type = SharedData::FileType::Unknown};
        EXPECT_TRUE(Persistence::doubleClickTriesEditor(options, unknown));
    }
}
