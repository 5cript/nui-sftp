#include <frontend/documents/languages.hpp>
#include <frontend/monaco_glue.hpp>
#include <utility/language.hpp>

#include <nui/frontend/val.hpp>

#include <algorithm>

namespace Documents
{
    namespace
    {
        /**
         * @brief The strings of the array @p object holds as @p key, none when it holds no array.
         */
        std::vector<std::string> stringsOf(Nui::val const& object, char const* key)
        {
            if (!object.hasOwnProperty(key) || !object[key].isArray())
                return {};
            const auto values = object[key];
            const auto length = values["length"].as<int>();
            std::vector<std::string> strings;
            strings.reserve(static_cast<std::size_t>(length));
            for (int index = 0; index < length; ++index)
            {
                if (values[index].isString())
                    strings.push_back(values[index].as<std::string>());
            }
            return strings;
        }

        std::vector<TextDocument::Language> readLanguages()
        {
            const auto listed = MonacoGlue::codeEditorUtility().call<Nui::val>("getLanguages");
            const auto length = listed["length"].as<int>();
            std::vector<TextDocument::Language> read;
            read.reserve(static_cast<std::size_t>(length));
            for (int index = 0; index < length; ++index)
            {
                const auto entry = listed[index];
                if (!entry.hasOwnProperty("id") || !entry["id"].isString())
                    continue;
                read.push_back({
                    .id = entry["id"].as<std::string>(),
                    .aliases = stringsOf(entry, "aliases"),
                    .extensions = stringsOf(entry, "extensions"),
                    .filenames = stringsOf(entry, "filenames"),
                });
            }
            return read;
        }

        std::string_view firstLineOf(std::string_view text)
        {
            return text.substr(0, text.find_first_of("\r\n"));
        }
    }

    std::vector<TextDocument::Language> const& languages()
    {
        static const auto read = readLanguages();
        return read;
    }

    std::string languageOf(Origin const& origin, std::string_view text)
    {
        const auto fileName = baseNameOf(origin);
        if (!fileName)
            return std::string{plainText};
        return TextDocument::matchLanguage(languages(), *fileName, firstLineOf(text)).value_or(std::string{plainText});
    }

    std::string languageAfterSaveAs(std::string const& current, Origin const& origin, std::string_view text)
    {
        const auto fileName = baseNameOf(origin);
        if (!fileName)
            return current;
        return TextDocument::languageAfterSaveAs(languages(), current, *fileName, firstLineOf(text));
    }

    std::string languageNameOf(TextDocument::Language const& known)
    {
        if (known.id == plainText)
            return language->get("documentEditor", "plainText");
        return std::string{TextDocument::languageName(known)};
    }

    std::optional<std::string> languageNameOf(std::string const& id)
    {
        const auto found = std::ranges::find(languages(), id, &TextDocument::Language::id);
        if (found == languages().end())
            return std::nullopt;
        return languageNameOf(*found);
    }
}
