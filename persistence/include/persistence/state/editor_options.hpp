#pragma once

#include <persistence/state_core.hpp>
#include <shared_data/directory_entry.hpp>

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
     * @brief The tab a new document tab is placed relative to. Terminal is the terminal used last.
     */
    enum class DocumentAnchor
    {
        FileExplorer,
        Terminal,
        OperationQueue,
        FileTracking,
        CommandHistory,
        CommandSnippets
    };
    BOOST_DESCRIBE_ENUM(
        DocumentAnchor,
        FileExplorer,
        Terminal,
        OperationQueue,
        FileTracking,
        CommandHistory,
        CommandSnippets
    )

    /**
     * @brief Where a new document tab goes next to its anchor: a tab in the anchor's tab area, or a split of that area.
     */
    enum class DocumentPlacementAction
    {
        Tab,
        SplitAbove,
        SplitBelow,
        SplitLeft,
        SplitRight
    };
    BOOST_DESCRIBE_ENUM(DocumentPlacementAction, Tab, SplitAbove, SplitBelow, SplitLeft, SplitRight)

    /**
     * @brief Where new document tabs open. A split is made once, the next documents join the area it made.
     */
    struct DocumentPlacement : public DefaultMissingMember
    {
        DocumentAnchor anchor{DocumentAnchor::Terminal};
        DocumentPlacementAction action{DocumentPlacementAction::Tab};
    };
    BOOST_DESCRIBE_STRUCT(DocumentPlacement, (), (anchor, action))

    /**
     * @brief Files up to this size open in the editor on a double click when they look like text, in bytes. It is the
     *        window detect() reads to tell text from binary data, so the whole file decides.
     */
    inline constexpr std::uint64_t doubleClickEditorSizeLimit = 64u * 1024u;

    /**
     * @brief The largest size limit of the editor the settings offer, in MiB. Hex shows every row of a file this
     *        large: the engines cap an element's height at about 33.5 million pixels, which at 8 bytes per row of
     *        21 pixels (font size 16) is 12.2 MiB.
     */
    inline constexpr int maximumEditorSizeLimitMebibytes = 12;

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
        DocumentPlacement documentPlacement{};
        /**
         * @brief A new document opens as a tab next to the document used last, while the session has one; otherwise
         *        documentPlacement applies.
         */
        bool nextToLastDocument{false};
        /** @brief A new document tab comes to the front of its tab area. */
        bool documentsToFront{true};
        /** @brief A double click opens a file that looks like text in the editor, up to doubleClickEditorSizeLimit. */
        bool doubleClickOpensText{true};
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
            hexBytesPerRow,
            documentPlacement,
            nextToLastDocument,
            documentsToFront,
            doubleClickOpensText)
    )

    /**
     * @brief Whether a double click on @p entry tries the editor first, not an external program: a file of at most
     *        doubleClickEditorSizeLimit bytes, or a link to one by the size of its target. Directories, special files
     *        and links whose target is not known keep the external program.
     */
    inline bool doubleClickTriesEditor(EditorOptions const& options, SharedData::DirectoryEntry const& entry)
    {
        const auto isFile = [](SharedData::DirectoryEntry const& file)
        {
            return file.type == SharedData::FileType::Regular || file.type == SharedData::FileType::Unknown;
        };
        auto const* const opened = entry.isSymlink() ? entry.resolvedTarget.get() : &entry;
        return options.doubleClickOpensText && opened != nullptr && isFile(*opened) &&
            opened->size <= doubleClickEditorSizeLimit;
    }

    /**
     * @brief The size limit of @p options in bytes, at least 1 MiB and at most maximumEditorSizeLimitMebibytes.
     */
    inline std::uint64_t editorSizeLimitOf(EditorOptions const& options)
    {
        const auto mebibytes = std::clamp(options.sizeLimitMebibytes, 1, maximumEditorSizeLimitMebibytes);
        return static_cast<std::uint64_t>(mebibytes) * 1024u * 1024u;
    }
}
