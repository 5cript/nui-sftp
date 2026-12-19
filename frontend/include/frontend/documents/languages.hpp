#pragma once

#include <frontend/documents/document_origin.hpp>
#include <text_document/language_match.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Documents
{
    /** @brief The language id of text without one. */
    inline constexpr std::string_view plainText{TextDocument::plainTextId};

    /**
     * @brief The languages Monaco knows, read from it on the first call.
     */
    std::vector<TextDocument::Language> const& languages();

    /**
     * @brief The language of the file of @p origin whose text is @p text, plainText when none matches.
     */
    std::string languageOf(Origin const& origin, std::string_view text);

    /**
     * @brief The language of a document in @p current after Save as to the file of @p origin, with @p text: plain
     *        text is matched again, any other stays.
     */
    std::string languageAfterSaveAs(std::string const& current, Origin const& origin, std::string_view text);

    /**
     * @brief The name of @p language to show.
     */
    std::string languageNameOf(TextDocument::Language const& language);

    /**
     * @brief The name of the language @p id to show.
     * @return Nothing for an id Monaco does not know.
     */
    std::optional<std::string> languageNameOf(std::string const& id);
}
