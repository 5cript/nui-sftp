#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace TextDocument
{
    /**
     * @brief A language of the editor, as monaco.languages.getLanguages() lists it.
     */
    struct Language
    {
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
     * @brief The program a "#!" line names, lower case and without its directories and version: "python" for
     *        "#!/usr/bin/env python3". The options and variables given to env are skipped.
     * @return Nothing when @p firstLine is no such line.
     */
    std::optional<std::string> shebangInterpreter(std::string_view firstLine);

    /**
     * @brief The language of a file: the one that lists its whole name, else the one with the longest extension it
     *        ends with, both ignoring case, else the one its shebang's program is named after (bash and the other
     *        shells are "shell", node is "javascript").
     * @param fileName The name without its directories.
     * @param firstLine The text's first line, without its ending.
     * @return The language's id, nothing when none matches.
     */
    std::optional<std::string>
    matchLanguage(std::span<Language const> languages, std::string_view fileName, std::string_view firstLine);
}
