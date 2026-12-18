#pragma once

/**
 * @brief Who opens a file in the editor, which decides what happens to a file the editor does not take.
 */
enum class EditorOpening
{
    /** @brief Open in Editor: a binary file shows in Hex, a too large one asks about the external program. */
    OpenInEditor,
    /**
     * @brief The double click: up to Persistence::doubleClickEditorSizeLimit, a binary, larger or special file goes to
     *        the external program without a question.
     */
    DoubleClick
};
