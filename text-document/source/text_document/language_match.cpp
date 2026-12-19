#include <text_document/language_match.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <ranges>
#include <utility>

namespace TextDocument
{
    namespace
    {
        /**
         * @brief The programs a shebang names, by name without version, and the id of their language.
         */
        constexpr auto interpreterLanguages = std::to_array<std::pair<std::string_view, std::string_view>>({
            {"ash", "shell"},
            {"bash", "shell"},
            {"dash", "shell"},
            {"ksh", "shell"},
            {"mksh", "shell"},
            {"sh", "shell"},
            {"zsh", "shell"},
            {"julia", "julia"},
            {"lua", "lua"},
            {"luajit", "lua"},
            {"node", "javascript"},
            {"nodejs", "javascript"},
            {"perl", "perl"},
            {"php", "php"},
            {"pwsh", "powershell"},
            {"python", "python"},
            {"rscript", "r"},
            {"ruby", "ruby"},
            {"tclsh", "tcl"},
            {"wish", "tcl"},
        });

        /** @brief The language of a first line that starts like an XML or SVG file. */
        constexpr std::string_view markupLanguage{"xml"};

        /** @brief What separates the words of a shebang. */
        constexpr std::string_view blanks{" \t"};

        /**
         * @brief @p character in lower case, for ASCII letters.
         */
        char lowerCase(char character)
        {
            if (character >= 'A' && character <= 'Z')
                return static_cast<char>(character - 'A' + 'a');
            return character;
        }

        /**
         * @brief @p text with its ASCII letters in lower case.
         */
        std::string lowerCase(std::string_view text)
        {
            std::string lower(text.size(), '\0');
            std::ranges::transform(
                text,
                lower.begin(),
                [](char character)
                {
                    return lowerCase(character);
                }
            );
            return lower;
        }

        /**
         * @brief Whether @p left and @p right are the same but for the case of ASCII letters.
         */
        bool equalIgnoringCase(std::string_view left, std::string_view right)
        {
            return std::ranges::equal(
                left,
                right,
                [](char leftCharacter, char rightCharacter)
                {
                    return lowerCase(leftCharacter) == lowerCase(rightCharacter);
                }
            );
        }

        /**
         * @brief Whether @p text ends with @p ending, ignoring the case of ASCII letters.
         */
        bool endsWithIgnoringCase(std::string_view text, std::string_view ending)
        {
            return ending.size() <= text.size() && equalIgnoringCase(text.substr(text.size() - ending.size()), ending);
        }

        /**
         * @brief The words of @p text between blanks.
         */
        std::vector<std::string_view> wordsOf(std::string_view text)
        {
            std::vector<std::string_view> words;
            auto start = text.find_first_not_of(blanks);
            while (start != std::string_view::npos)
            {
                const auto end = std::min(text.find_first_of(blanks, start), text.size());
                words.push_back(text.substr(start, end - start));
                start = text.find_first_not_of(blanks, end);
            }
            return words;
        }

        /**
         * @brief The last part of the path @p path, after its last slash.
         */
        std::string_view withoutDirectories(std::string_view path)
        {
            const auto slash = path.rfind('/');
            if (slash == std::string_view::npos)
                return path;
            return path.substr(slash + 1);
        }

        /**
         * @brief @p name without the digits, dots and dashes it ends with: "python" for "python3.11".
         */
        std::string_view withoutVersion(std::string_view name)
        {
            const auto end = name.find_last_not_of("0123456789.-");
            if (end == std::string_view::npos)
                return {};
            return name.substr(0, end + 1);
        }

        /**
         * @brief The program env runs: the first word that is no option and no variable.
         */
        std::optional<std::string_view> programOfEnv(std::span<std::string_view const> arguments)
        {
            const auto program = std::ranges::find_if(
                arguments,
                [](std::string_view argument)
                {
                    return !argument.starts_with('-') && !argument.contains('=');
                }
            );
            if (program == arguments.end())
                return std::nullopt;
            return *program;
        }

        /**
         * @brief The id of @p wanted if @p languages has it.
         */
        std::optional<std::string> known(std::span<Language const> languages, std::string_view wanted)
        {
            if (std::ranges::find(languages, wanted, &Language::id) == languages.end())
                return std::nullopt;
            return std::string{wanted};
        }

        /**
         * @brief The language that lists @p fileName as a whole name, the last listed of several.
         */
        std::optional<std::string> byFileName(std::span<Language const> languages, std::string_view fileName)
        {
            auto lastFirst = languages | std::views::reverse;
            const auto named = std::ranges::find_if(
                lastFirst,
                [fileName](Language const& language)
                {
                    return std::ranges::any_of(
                        language.filenames,
                        [fileName](std::string const& filename)
                        {
                            return equalIgnoringCase(filename, fileName);
                        }
                    );
                }
            );
            if (named == lastFirst.end())
                return std::nullopt;
            return named->id;
        }

        /**
         * @brief The language with the longest extension @p fileName ends with, the last listed of several.
         */
        std::optional<std::string> byExtension(std::span<Language const> languages, std::string_view fileName)
        {
            std::size_t longest{0u};
            std::optional<std::string> matched{};
            for (auto const& language : languages)
            {
                for (auto const& extension : language.extensions)
                {
                    if (extension.size() >= longest && !extension.empty() && endsWithIgnoringCase(fileName, extension))
                    {
                        longest = extension.size();
                        matched = language.id;
                    }
                }
            }
            return matched;
        }

        /**
         * @brief The language of the program a shebang in @p firstLine names.
         */
        std::optional<std::string> byInterpreter(std::span<Language const> languages, std::string_view firstLine)
        {
            const auto interpreter = shebangInterpreter(firstLine);
            if (!interpreter)
                return std::nullopt;
            const auto listed = std::ranges::find(
                interpreterLanguages,
                *interpreter,
                [](auto const& entry)
                {
                    return entry.first;
                }
            );
            if (listed == interpreterLanguages.end())
                return std::nullopt;
            return known(languages, listed->second);
        }

        /**
         * @brief Whether @p firstLine starts with "<!doctype", blanks and "svg", in that case.
         */
        bool startsWithSvgDoctype(std::string_view firstLine)
        {
            constexpr std::string_view doctype{"<!doctype"};
            if (!firstLine.starts_with(doctype))
                return false;
            const auto rest = firstLine.substr(doctype.size());
            const auto name = rest.find_first_not_of(blanks);
            return name != 0u && name != std::string_view::npos && rest.substr(name).starts_with("svg");
        }

        /**
         * @brief XML for a first line that starts like an XML or SVG file, as Monaco's first line rule of XML.
         */
        std::optional<std::string> byMarkup(std::span<Language const> languages, std::string_view firstLine)
        {
            if (!firstLine.starts_with("<?xml") && !firstLine.starts_with("<svg") && !startsWithSvgDoctype(firstLine))
                return std::nullopt;
            return known(languages, markupLanguage);
        }
    }

    std::string_view languageName(Language const& language)
    {
        if (language.aliases.empty())
            return language.id;
        return language.aliases.front();
    }

    bool namesContain(Language const& language, std::string_view part)
    {
        const auto contains = [lowerPart = lowerCase(part)](std::string_view name)
        {
            return lowerCase(name).contains(lowerPart);
        };
        return contains(language.id) || std::ranges::any_of(language.aliases, contains);
    }

    std::vector<Language const*> sortedByName(std::span<Language const> languages, std::string_view firstId)
    {
        std::vector<Language const*> sorted;
        sorted.reserve(languages.size());
        for (auto const& language : languages)
            sorted.push_back(&language);
        std::ranges::stable_sort(
            sorted,
            [firstId](Language const* left, Language const* right)
            {
                const auto leftFirst = left->id == firstId;
                const auto rightFirst = right->id == firstId;
                if (leftFirst != rightFirst)
                    return leftFirst;
                return lowerCase(languageName(*left)) < lowerCase(languageName(*right));
            }
        );
        return sorted;
    }

    std::optional<std::string> firstContaining(std::span<Language const* const> languages, std::string_view part)
    {
        if (part.empty())
            return std::nullopt;
        const auto first = std::ranges::find_if(
            languages,
            [part](Language const* language)
            {
                return namesContain(*language, part);
            }
        );
        if (first == languages.end())
            return std::nullopt;
        return (*first)->id;
    }

    std::optional<std::string> shebangInterpreter(std::string_view firstLine)
    {
        if (!firstLine.starts_with("#!"))
            return std::nullopt;
        const auto words = wordsOf(firstLine.substr(2));
        if (words.empty())
            return std::nullopt;
        auto program = std::optional<std::string_view>{words.front()};
        if (withoutDirectories(words.front()) == "env")
            program = programOfEnv(std::span{words}.subspan(1));
        if (!program)
            return std::nullopt;
        const auto name = withoutVersion(withoutDirectories(*program));
        if (name.empty())
            return std::nullopt;
        return lowerCase(name);
    }

    std::optional<std::string>
    matchLanguage(std::span<Language const> languages, std::string_view fileName, std::string_view firstLine)
    {
        if (auto named = byFileName(languages, fileName))
            return named;
        if (auto extended = byExtension(languages, fileName))
            return extended;
        if (auto interpreted = byInterpreter(languages, firstLine))
            return interpreted;
        return byMarkup(languages, firstLine);
    }

    std::string languageAfterSaveAs(
        std::span<Language const> languages,
        std::string_view currentId,
        std::string_view fileName,
        std::string_view firstLine
    )
    {
        if (currentId != plainTextId)
            return std::string{currentId};
        return matchLanguage(languages, fileName, firstLine).value_or(std::string{plainTextId});
    }
}
