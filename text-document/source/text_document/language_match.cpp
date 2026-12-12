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
         * @brief Programs whose name is no name of their language.
         */
        constexpr auto interpreterLanguages = std::to_array<std::pair<std::string_view, std::string_view>>({
            {"ash", "shell"},
            {"bash", "shell"},
            {"dash", "shell"},
            {"ksh", "shell"},
            {"mksh", "shell"},
            {"zsh", "shell"},
            {"node", "javascript"},
            {"nodejs", "javascript"},
            {"pwsh", "powershell"},
            {"rscript", "r"},
            {"tclsh", "tcl"},
            {"wish", "tcl"},
        });

        constexpr std::string_view blanks{" \t"};

        char lowerCase(char character)
        {
            if (character >= 'A' && character <= 'Z')
                return static_cast<char>(character - 'A' + 'a');
            return character;
        }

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

        std::string_view withoutDirectories(std::string_view path)
        {
            const auto slash = path.rfind('/');
            if (slash == std::string_view::npos)
                return path;
            return path.substr(slash + 1);
        }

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

        bool namesLanguage(Language const& language, std::string_view name)
        {
            return equalIgnoringCase(language.id, name) ||
                std::ranges::any_of(
                    language.aliases,
                    [name](std::string const& alias)
                    {
                        return equalIgnoringCase(alias, name);
                    }
                );
        }

        std::optional<std::string> byFileName(std::span<Language const> languages, std::string_view fileName)
        {
            const auto named = std::ranges::find_if(
                languages,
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
            if (named == languages.end())
                return std::nullopt;
            return named->id;
        }

        std::optional<std::string> byExtension(std::span<Language const> languages, std::string_view fileName)
        {
            std::size_t longest{0u};
            std::optional<std::string> matched{};
            for (auto const& language : languages)
            {
                for (auto const& extension : language.extensions)
                {
                    if (extension.size() > longest && endsWithIgnoringCase(fileName, extension))
                    {
                        longest = extension.size();
                        matched = language.id;
                    }
                }
            }
            return matched;
        }

        std::optional<std::string> byInterpreter(std::span<Language const> languages, std::string_view firstLine)
        {
            const auto interpreter = shebangInterpreter(firstLine);
            if (!interpreter)
                return std::nullopt;
            const auto renamed = std::ranges::find(
                interpreterLanguages,
                *interpreter,
                [](auto const& entry)
                {
                    return entry.first;
                }
            );
            const auto name = renamed == interpreterLanguages.end() ? std::string_view{*interpreter} : renamed->second;
            const auto named = std::ranges::find_if(
                languages,
                [name](Language const& language)
                {
                    return namesLanguage(language, name);
                }
            );
            if (named == languages.end())
                return std::nullopt;
            return named->id;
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
        const auto contains = [lowerPart = lowerCase(part)](std::string_view name) {
            return lowerCase(name).contains(lowerPart);
        };
        return contains(language.id) || std::ranges::any_of(language.aliases, contains);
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
        return byInterpreter(languages, firstLine);
    }
}
