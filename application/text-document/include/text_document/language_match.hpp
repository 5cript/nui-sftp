#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /** @brief The id of the language of text without one. */
    inline constexpr std::string_view plainTextId{"plaintext"};

    /**
     * @brief A language of the editor, as monaco.languages.getLanguages() lists it.
     */
    struct Language
    {
        /** @brief Monaco's id, "shell". */
        std::string id;
        /** @brief Its names, the first is the one shown. */
        std::vector<std::string> aliases{};
        /** @brief Endings of file names with their dot, ".sh". */
        std::vector<std::string> extensions{};
        /** @brief Whole file names, "Dockerfile". */
        std::vector<std::string> filenames{};
    };

    /**
     * @brief The name of @p language to show: its first alias, its id without one.
     */
    std::string_view languageName(Language const& language);

    /**
     * @brief Whether the id or a name of @p language contains @p part, ignoring case. All contain the empty text.
     */
    bool namesContain(Language const& language, std::string_view part);

    /**
     * @brief @p languages sorted by name ignoring case, the one with the id @p firstId first.
     */
    std::vector<Language const*> sortedByName(std::span<Language const> languages, std::string_view firstId);

    /**
     * @brief The id of the first of @p languages whose id or a name contains @p part, ignoring case.
     * @return Nothing for an empty @p part, or when none contains it.
     */
    std::optional<std::string> firstContaining(std::span<Language const* const> languages, std::string_view part);

    /**
     * @brief The program a "#!" line names, lower case and without its directories and version: "python" for
     *        "#!/usr/bin/env python3". The options and variables given to env are skipped.
     * @return Nothing when @p firstLine is no such line.
     */
    std::optional<std::string> shebangInterpreter(std::string_view firstLine);

    /**
     * @brief The language of a file, in Monaco's order: the one that lists its whole name, else the one with the
     *        longest extension it ends with, both ignoring case and the last listed winning a tie, else by the first
     *        line: the language of a known shebang program (sh, bash and the other shells are "shell", python3 is
     *        "python", node is "javascript"), or XML for a line starting with "<?xml", "<svg" or "<!doctype svg".
     * @param fileName The name without its directories.
     * @param firstLine The text's first line, without its ending.
     * @return The language's id, nothing when none matches.
     */
    std::optional<std::string>
    matchLanguage(std::span<Language const> languages, std::string_view fileName, std::string_view firstLine);

    /**
     * @brief The language of a document after Save as: one other than plain text, chosen or matched, stays; plain text
     *        is matched again like at open, by the new @p fileName and @p firstLine.
     * @param currentId The document's language before.
     * @return The language's id, plainTextId when none matches.
     */
    std::string languageAfterSaveAs(
        std::span<Language const> languages,
        std::string_view currentId,
        std::string_view fileName,
        std::string_view firstLine
    );
}
