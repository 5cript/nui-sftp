#pragma once

#include <nui/frontend/val.hpp>

namespace MonacoGlue
{
    /**
     * @brief The JS side of the editors: static/source/code_editor.ts, exposed as globalThis.codeEditor.
     */
    inline Nui::val codeEditorUtility()
    {
        return Nui::val::global("codeEditor");
    }

    /**
     * @brief Whether @p value holds something, neither undefined nor null.
     */
    inline bool isSet(Nui::val const& value)
    {
        return !value.isUndefined() && !value.isNull();
    }
}
