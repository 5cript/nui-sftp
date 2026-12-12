#pragma once

#include <paths/local_path.hpp>
#include <text_document/language_match.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace Documents
{
    /** @brief The language id of text without one. */
    inline constexpr std::string_view plainText{"plaintext"};

    /**
     * @brief The languages Monaco knows, read from it on the first call.
     */
    std::vector<TextDocument::Language> const& languages();

    /**
     * @brief The language of the file at @p path whose text is @p text, plainText when none matches.
     */
    std::string languageOf(Paths::LocalPath const& path, std::string_view text);

    /**
     * @brief The name of @p language to show.
     */
    std::string languageNameOf(TextDocument::Language const& language);

    /**
     * @brief The name of the language @p id to show, the id itself for an unknown one.
     */
    std::string languageNameOf(std::string const& id);
}
