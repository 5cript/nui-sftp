#pragma once

#include <persistence/state_core.hpp>

#include <algorithm>
#include <cstdint>
#include <string>

namespace Persistence
{
    /**
     * @brief Which whitespace the editor marks: Monaco's renderWhitespace.
     */
    enum class EditorWhitespace
    {
        None,
        Boundary,
        Selection,
        Trailing,
        All
    };
    BOOST_DESCRIBE_ENUM(EditorWhitespace, None, Boundary, Selection, Trailing, All)

    /**
     * @brief The ending of new lines in a document whose bytes hold no line break.
     */
    enum class EditorLineEnding
    {
        Lf,
        CrLf
    };
    BOOST_DESCRIBE_ENUM(EditorLineEnding, Lf, CrLf)

    /**
     * @brief The bytes a row of the Hex view shows. Automatic: 16, or 8 when 16 do not fit the tab's width.
     */
    enum class HexBytesPerRow
    {
        Automatic,
        Eight,
        Sixteen
    };
    BOOST_DESCRIBE_ENUM(HexBytesPerRow, Automatic, Eight, Sixteen)

    /**
     * @brief The largest size limit of the editor the settings offer, in MiB. A file is sent to the page as base64 in
     *        one string, which stays below the string length limit of the engines up to about 380 MiB.
     */
    inline constexpr int maximumEditorSizeLimitMebibytes = 256;

    struct EditorOptions : public DefaultMissingMember
    {
        std::string fontFamily{"Inconsolata, Hack, JetBrains Mono, Terminus, Fixed, monospace"};
        int fontSize{14};
        int tabSize{4};
        bool insertSpaces{true};
        bool wordWrap{false};
        EditorWhitespace renderWhitespace{EditorWhitespace::Selection};
        /** @brief Larger files are not opened in the editor, in MiB. */
        int sizeLimitMebibytes{10};
        EditorLineEnding defaultLineEnding{EditorLineEnding::Lf};
        HexBytesPerRow hexBytesPerRow{HexBytesPerRow::Automatic};
    };
    BOOST_DESCRIBE_STRUCT(
        EditorOptions,
        (),
        (fontFamily,
            fontSize,
            tabSize,
            insertSpaces,
            wordWrap,
            renderWhitespace,
            sizeLimitMebibytes,
            defaultLineEnding,
            hexBytesPerRow)
    )

    /**
     * @brief The size limit of @p options in bytes, at least 1 MiB and at most maximumEditorSizeLimitMebibytes.
     */
    inline std::uint64_t editorSizeLimitOf(EditorOptions const& options)
    {
        const auto mebibytes = std::clamp(options.sizeLimitMebibytes, 1, maximumEditorSizeLimitMebibytes);
        return static_cast<std::uint64_t>(mebibytes) * 1024u * 1024u;
    }
}
