#pragma once

#include <text_document/language_match.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace Test
{
    namespace LanguageMatchDetail
    {
        /**
         * @brief Some languages as Monaco lists them.
         */
        inline std::vector<TextDocument::Language> const& languages()
        {
            static const std::vector<TextDocument::Language> listed{
                {.id = "plaintext", .aliases = {"Plain Text", "text"}, .extensions = {".txt"}},
                {.id = "ini",
                    .aliases = {"Ini", "ini"},
                    .extensions = {".ini", ".properties", ".gitconfig"},
                    .filenames = {"config", ".gitattributes", ".gitconfig", ".editorconfig"}},
                {.id = "json", .aliases = {"JSON", "json"}, .extensions = {".json", ".babelrc"}},
                {.id = "shell", .aliases = {"Shell", "sh"}, .extensions = {".sh", ".bash"}},
                {.id = "python", .aliases = {"Python", "py"}, .extensions = {".py", ".rpy", ".pyw"}},
                {.id = "javascript", .aliases = {"JavaScript", "javascript", "js"}, .extensions = {".js"}},
                {.id = "typescript", .aliases = {"TypeScript", "ts"}, .extensions = {".ts"}},
                {.id = "dockerfile",
                    .aliases = {"Dockerfile"},
                    .extensions = {".dockerfile"},
                    .filenames = {"Dockerfile"}},
                {.id = "perl", .aliases = {"Perl", "pl"}, .extensions = {".pl", ".pm"}},
                {.id = "yaml", .aliases = {"YAML", "yaml", "YML", "yml"}, .extensions = {".yaml", ".yml"}},
                {.id = "pascal", .aliases = {"Pascal", "pas"}, .extensions = {".pas", ".p", ".pp"}},
                {.id = "ruby", .aliases = {"Ruby", "rb"}, .extensions = {".rb", ".rbx", ".pp"}},
                {.id = "powershell", .aliases = {"PowerShell", "powershell", "ps", "ps1"}, .extensions = {".ps1"}},
                {.id = "r", .aliases = {"R", "r"}, .extensions = {".r"}},
                {.id = "tcl", .aliases = {"tcl", "Tcl"}, .extensions = {".tcl"}},
                {.id = "lua", .aliases = {"Lua", "lua"}, .extensions = {".lua"}},
                {.id = "elixir", .aliases = {"Elixir", "elixir", "ex"}, .extensions = {".ex", ".exs"}},
                {.id = "less", .aliases = {"Less", "less"}, .extensions = {".less"}},
                {.id = "powerquery", .aliases = {"PQ", "M", "Power Query"}, .extensions = {".pq"}},
                {.id = "xml", .aliases = {"XML", "xml"}, .extensions = {".xml", ".svg"}},
                {.id = "unnamed"},
            };
            return listed;
        }

        inline std::optional<std::string> matched(std::string_view fileName, std::string_view firstLine = {})
        {
            return TextDocument::matchLanguage(languages(), fileName, firstLine);
        }
    }

    TEST(LanguageMatchTests, TheNameIsTheFirstAliasOrTheId)
    {
        EXPECT_EQ(TextDocument::languageName(LanguageMatchDetail::languages()[0]), "Plain Text");
        EXPECT_EQ(TextDocument::languageName(LanguageMatchDetail::languages().back()), "unnamed");
    }

    TEST(LanguageMatchTests, ALanguageIsFoundByAPartOfItsIdOrNamesIgnoringCase)
    {
        auto const& yaml = LanguageMatchDetail::languages()[9];
        EXPECT_TRUE(TextDocument::namesContain(yaml, "yam"));
        EXPECT_TRUE(TextDocument::namesContain(yaml, "YML"));
        EXPECT_TRUE(TextDocument::namesContain(yaml, "ml"));
        EXPECT_TRUE(TextDocument::namesContain(yaml, ""));
        EXPECT_FALSE(TextDocument::namesContain(yaml, "json"));
        EXPECT_FALSE(TextDocument::namesContain(yaml, ".yml"));

        auto const& plainText = LanguageMatchDetail::languages()[0];
        EXPECT_TRUE(TextDocument::namesContain(plainText, "plain t"));
        EXPECT_TRUE(TextDocument::namesContain(plainText, "TEXT"));
        EXPECT_TRUE(TextDocument::namesContain(LanguageMatchDetail::languages().back(), "named"));
    }

    TEST(LanguageMatchTests, AnExtensionMatchesIgnoringCase)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("deploy.sh"), "shell");
        EXPECT_EQ(matched("DEPLOY.SH"), "shell");
        EXPECT_EQ(matched("settings.Json"), "json");
        EXPECT_EQ(matched("compose.yml"), "yaml");
    }

    TEST(LanguageMatchTests, TheLongestExtensionWins)
    {
        EXPECT_EQ(LanguageMatchDetail::matched("types.d.ts"), "typescript");

        auto languages = LanguageMatchDetail::languages();
        languages.push_back({.id = "declarations", .extensions = {".d.ts"}});
        EXPECT_EQ(TextDocument::matchLanguage(languages, "types.d.ts", ""), "declarations");
        EXPECT_EQ(TextDocument::matchLanguage(languages, "types.ts", ""), "typescript");
    }

    TEST(LanguageMatchTests, TheLastListedWinsATie)
    {
        EXPECT_EQ(LanguageMatchDetail::matched("site.pp"), "ruby");

        auto languages = LanguageMatchDetail::languages();
        languages.push_back({.id = "later", .filenames = {"Dockerfile"}});
        EXPECT_EQ(TextDocument::matchLanguage(languages, "Dockerfile", ""), "later");
    }

    TEST(LanguageMatchTests, AWholeFileNameWinsOverAnExtension)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("Dockerfile"), "dockerfile");
        EXPECT_EQ(matched("dockerfile"), "dockerfile");
        EXPECT_EQ(matched("config"), "ini");
        EXPECT_EQ(matched(".gitconfig"), "ini");

        auto languages = LanguageMatchDetail::languages();
        languages.push_back({.id = "special", .filenames = {"special.json"}});
        EXPECT_EQ(TextDocument::matchLanguage(languages, "special.json", ""), "special");
        EXPECT_EQ(TextDocument::matchLanguage(languages, "other.json", ""), "json");
    }

    TEST(LanguageMatchTests, AFileNameMatchesOnlyWhole)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("myconfig"), std::nullopt);
        EXPECT_EQ(matched("config.bak"), std::nullopt);
        EXPECT_EQ(matched("Dockerfile.old"), std::nullopt);
    }

    TEST(LanguageMatchTests, NothingMatchesAFileWithoutHints)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("notes"), std::nullopt);
        EXPECT_EQ(matched(""), std::nullopt);
        EXPECT_EQ(matched("archive.tar"), std::nullopt);
        EXPECT_EQ(matched("notes", "just text"), std::nullopt);
        EXPECT_EQ(TextDocument::matchLanguage({}, "deploy.sh", "#!/bin/sh"), std::nullopt);
    }

    TEST(LanguageMatchTests, AShebangNamesTheLanguageOfAFileWithoutExtension)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("deploy", "#!/bin/sh"), "shell");
        EXPECT_EQ(matched("deploy", "#!/bin/bash -e"), "shell");
        EXPECT_EQ(matched("deploy", "#!/usr/bin/zsh"), "shell");
        EXPECT_EQ(matched("tool", "#!/usr/bin/env python3"), "python");
        EXPECT_EQ(matched("tool", "#!/usr/bin/python3.11"), "python");
        EXPECT_EQ(matched("server", "#!/usr/bin/env node"), "javascript");
        EXPECT_EQ(matched("report", "#! /usr/bin/perl -w"), "perl");
        EXPECT_EQ(matched("tool", "#!/usr/bin/pwsh"), "powershell");
        EXPECT_EQ(matched("tool", "#!/usr/bin/Rscript"), "r");
        EXPECT_EQ(matched("tool", "#!/usr/bin/tclsh"), "tcl");
        EXPECT_EQ(matched("tool", "#!/usr/bin/wish"), "tcl");
        EXPECT_EQ(matched("tool", "#!/usr/bin/env luajit"), "lua");
    }

    TEST(LanguageMatchTests, AShebangProgramNamedLikeALanguageMatchesNothing)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("tool", "#!/usr/bin/ex -s"), std::nullopt);
        EXPECT_EQ(matched("tool", "#!/usr/bin/less"), std::nullopt);
        EXPECT_EQ(matched("tool", "#!/usr/bin/m4"), std::nullopt);
    }

    TEST(LanguageMatchTests, AFirstLineStartingLikeXmlIsXml)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("pom", "<?xml version=\"1.0\"?>"), "xml");
        EXPECT_EQ(matched("logo", "<svg xmlns=\"http://www.w3.org/2000/svg\">"), "xml");
        EXPECT_EQ(matched("logo", "<!doctype svg>"), "xml");
        EXPECT_EQ(matched("logo", "<!doctype \t svg>"), "xml");
        EXPECT_EQ(matched("page", "<!doctype html>"), std::nullopt);
        EXPECT_EQ(matched("page", "<!doctypesvg>"), std::nullopt);
        EXPECT_EQ(matched("notes", " <?xml"), std::nullopt);
        EXPECT_EQ(matched("notes.txt", "<?xml version=\"1.0\"?>"), "plaintext");
    }

    TEST(LanguageMatchTests, AnExtensionWinsOverAShebang)
    {
        EXPECT_EQ(LanguageMatchDetail::matched("tool.py", "#!/bin/sh"), "python");
    }

    TEST(LanguageMatchTests, AShebangOfAnUnknownProgramMatchesNothing)
    {
        using LanguageMatchDetail::matched;
        EXPECT_EQ(matched("tool", "#!/usr/bin/awk -f"), std::nullopt);
        EXPECT_EQ(matched("tool", "#!"), std::nullopt);
        EXPECT_EQ(matched("tool", "# !/bin/sh"), std::nullopt);
    }

    TEST(LanguageMatchTests, TheProgramOfAShebangSkipsEnvsOptionsAndVariables)
    {
        using TextDocument::shebangInterpreter;
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/env -S python3 -u"), "python");
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/env LANG=C bash"), "bash");
        EXPECT_EQ(shebangInterpreter("#!/bin/env -i PATH=/bin perl"), "perl");
        EXPECT_EQ(shebangInterpreter("#!env ruby"), "ruby");
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/env"), std::nullopt);
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/env -S"), std::nullopt);
    }

    TEST(LanguageMatchTests, TheProgramOfAShebangLosesItsVersionAndCase)
    {
        using TextDocument::shebangInterpreter;
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/Rscript"), "rscript");
        EXPECT_EQ(shebangInterpreter("#!/usr/bin/lua5.4"), "lua");
        EXPECT_EQ(shebangInterpreter("#!/opt/3.11"), std::nullopt);
        EXPECT_EQ(shebangInterpreter("#!\t/bin/sh"), "sh");
        EXPECT_EQ(shebangInterpreter("no shebang"), std::nullopt);
        EXPECT_EQ(shebangInterpreter(""), std::nullopt);
    }

    TEST(LanguageMatchTests, LanguagesAreSortedByNameIgnoringCaseWithOneFirst)
    {
        const std::vector<TextDocument::Language> languages{
            {.id = "b", .aliases = {"beta"}},
            {.id = "plaintext", .aliases = {"Plain Text"}},
            {.id = "a", .aliases = {"ATS"}},
            {.id = "c", .aliases = {"Apex"}},
        };
        const auto sorted = TextDocument::sortedByName(languages, "plaintext");
        ASSERT_EQ(sorted.size(), 4u);
        EXPECT_EQ(sorted[0]->id, "plaintext");
        EXPECT_EQ(sorted[1]->id, "c");
        EXPECT_EQ(sorted[2]->id, "a");
        EXPECT_EQ(sorted[3]->id, "b");
    }

    TEST(LanguageMatchTests, TheFirstLanguageContainingAPartIsFound)
    {
        const auto sorted = TextDocument::sortedByName(LanguageMatchDetail::languages(), "plaintext");
        EXPECT_EQ(TextDocument::firstContaining(sorted, "pyth"), "python");
        EXPECT_EQ(TextDocument::firstContaining(sorted, "SCRIPT"), "javascript");
        EXPECT_EQ(TextDocument::firstContaining(sorted, "t"), "plaintext");
        EXPECT_EQ(TextDocument::firstContaining(sorted, ""), std::nullopt);
        EXPECT_EQ(TextDocument::firstContaining(sorted, "cobol"), std::nullopt);
    }

    TEST(LanguageMatchTests, PlainTextIsMatchedAgainAfterSaveAs)
    {
        const auto& languages = LanguageMatchDetail::languages();
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "plaintext", "deploy.sh", ""), "shell");
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "plaintext", "deploy", "#!/bin/sh"), "shell");
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "plaintext", "Dockerfile", ""), "dockerfile");
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "plaintext", "notes", "just text"), "plaintext");
    }

    TEST(LanguageMatchTests, AnyOtherLanguageStaysAfterSaveAs)
    {
        const auto& languages = LanguageMatchDetail::languages();
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "python", "notes.txt", ""), "python");
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "python", "deploy.sh", "#!/bin/sh"), "python");
        EXPECT_EQ(TextDocument::languageAfterSaveAs(languages, "unknown", "deploy.sh", ""), "unknown");
    }
}
