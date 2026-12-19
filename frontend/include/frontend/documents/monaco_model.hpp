#pragma once

#include <persistence/state/editor_options.hpp>
#include <text_document/line_endings.hpp>

#include <nui/frontend/val.hpp>

#include <functional>
#include <optional>
#include <string>

namespace Documents
{
    /**
     * @brief The Monaco options of the editor settings @p options: font, indentation, word wrap and whitespace.
     */
    Nui::val monacoSettingsOf(Persistence::EditorOptions const& options);

    /**
     * @brief A Monaco text model, from construction to destruction, that tells whether it differs from the state last
     *        marked saved. Monaco's alternative version id decides, so undoing back to that state counts as saved.
     *
     * The JS side is static/source/code_editor.ts, exposed as globalThis.codeEditor.
     */
    class MonacoModel
    {
      public:
        /**
         * @param language A Monaco language id, "plaintext" for none.
         * @param lineEnding Lf or CrLf, what new lines get.
         * @param onDirtyChange Called with the new state each time it flips.
         * @param onLineEndingChange Called with the new line ending each time it changes, an undo included.
         * @param onContentChange Called with each content change event, before the dirty state follows it.
         */
        MonacoModel(
            std::string const& text,
            std::string const& language,
            TextDocument::LineEnding lineEnding,
            std::function<void(bool dirty)> onDirtyChange,
            std::function<void(TextDocument::LineEnding)> onLineEndingChange,
            std::function<void(Nui::val const& event)> onContentChange = {}
        );
        ~MonacoModel();
        MonacoModel(MonacoModel const&) = delete;
        MonacoModel& operator=(MonacoModel const&) = delete;
        MonacoModel(MonacoModel&&) = delete;
        MonacoModel& operator=(MonacoModel&&) = delete;

        /**
         * @brief The whole text with the model's line ending.
         */
        std::string text() const;

        /**
         * @brief Whether the model differs from the state last marked saved.
         */
        bool dirty() const;

        /**
         * @brief The state of the text as Monaco's alternative version id, to be marked saved once it is.
         */
        int version() const;

        /**
         * @brief Makes @p version, taken with the text that was saved, the saved state. Edits made since stay dirty.
         */
        void markSaved(int version);

        /**
         * @brief Makes no state of the text the saved one, for a text made from another model that differs from what
         *        was saved. Undo cannot reach it; the next save marks its state saved.
         */
        void markUnsaved();

        /**
         * @brief Replaces the text and the line ending for new lines, without undo history, and makes that the saved
         *        state.
         */
        void replaceSaved(std::string const& text, TextDocument::LineEnding lineEnding);

        /**
         * @brief Gives every line @p lineEnding, as one step an undo takes back.
         */
        void pushLineEnding(TextDocument::LineEnding lineEnding);

        /**
         * @brief Shows the text in the language with the Monaco id @p language.
         */
        void setLanguage(std::string const& language);

        /**
         * @brief Creates an editor in @p host that shows the model. Dispose it with codeEditor.dispose, the model
         *        stays.
         *
         * @param settings The editor settings, see monacoSettingsOf().
         */
        Nui::val attach(Nui::val const& host, bool readOnly, Nui::val const& settings) const;

        /**
         * @brief The Monaco model itself.
         */
        Nui::val const& handle() const;

      private:
        void updateDirty();

        /**
         * @brief Takes the line ending a content change @p event reports, and tells when it changed.
         */
        void updateLineEnding(Nui::val const& event);

        Nui::val model_;
        Nui::val changeSubscription_{Nui::val::undefined()};
        std::function<void(bool)> onDirtyChange_;
        /** @brief Called with the new line ending each time it changes. */
        std::function<void(TextDocument::LineEnding)> onLineEndingChange_;
        /** @brief Called with each content change event, before the dirty state follows it. */
        std::function<void(Nui::val const&)> onContentChange_;
        /** @brief The version last marked saved, nothing once markUnsaved made none of them saved. */
        std::optional<int> savedVersion_{};
        bool dirty_{false};
        /** @brief The line ending of every line, as the last content change reported it. */
        TextDocument::LineEnding lineEnding_;
    };
}
