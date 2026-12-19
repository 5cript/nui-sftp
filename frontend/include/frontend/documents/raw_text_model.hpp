#pragma once

#include <frontend/documents/monaco_model.hpp>
#include <text_document/line_endings.hpp>
#include <text_document/raw_text_lines.hpp>

#include <nui/frontend/val.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Documents
{
    /**
     * @brief What the bar and the banners of a Raw text document show about its lines.
     */
    struct RawTextFacts
    {
        /**
         * @brief How many lines end in LF, CRLF and a lone CR, nothing once the endings are lost.
         */
        std::optional<TextDocument::EndingCounts> endingCounts{};

        /**
         * @brief How many characters are escapes: bytes that are not valid UTF-8, and escapes typed or pasted.
         */
        std::size_t escapedCount{0};

        /**
         * @brief The lines (from 1) whose lone CR comes before an empty line, ascending. None once the endings are
         *        lost.
         */
        std::vector<std::size_t> ambiguousLines{};

        /**
         * @brief Equal when every member is.
         */
        bool operator==(RawTextFacts const&) const = default;
    };

    /**
     * @brief The Monaco model of a document in Raw text: the escaped text with LF as its only line break, and the
     *        real ending of every line next to it, so that saving writes back every byte nobody edited.
     */
    class RawTextModel
    {
      public:
        /**
         * @param split The escaped text, split at its line breaks.
         * @param defaultEnding The ending of line breaks that edits insert.
         * @param language A Monaco language id, "plaintext" for none.
         * @param onDirtyChange Called with the new state each time it flips.
         * @param onLinesLost Called once when an edit does not fit the line endings: the text can no longer be
         *                    saved byte for byte.
         * @param onLinesChange Called after each change of the text, and after replaceSaved.
         */
        RawTextModel(
            TextDocument::SplitText split,
            TextDocument::LineEnding defaultEnding,
            std::string const& language,
            std::function<void(bool dirty)> onDirtyChange,
            std::function<void()> onLinesLost,
            std::function<void()> onLinesChange
        );
        ~RawTextModel();
        RawTextModel(RawTextModel const&) = delete;
        RawTextModel& operator=(RawTextModel const&) = delete;
        RawTextModel(RawTextModel&&) = delete;
        RawTextModel& operator=(RawTextModel&&) = delete;

        /**
         * @brief The Monaco model that holds the escaped text.
         */
        MonacoModel& model();
        MonacoModel const& model() const;

        /**
         * @brief The bytes the text stands for, each line with its ending, nothing once the endings are lost.
         */
        std::optional<std::string> bytes(bool byteOrderMark) const;

        /**
         * @brief Replaces the text, without undo history, and makes it the saved state.
         */
        void replaceSaved(TextDocument::SplitText split, TextDocument::LineEnding defaultEnding);

        /**
         * @brief The ending of every line and the escapes, as the text's change events left them.
         */
        TextDocument::RawTextLines const& lines() const;

        /**
         * @brief The line ending counts, the escapes and the lone CRs before an empty line, as they are now. Once the
         *        endings are lost only the escapes: the endings no longer describe the lines.
         */
        RawTextFacts facts() const;

        /**
         * @brief Makes line breaks that edits insert end in @p ending.
         */
        void defaultEnding(TextDocument::LineEnding ending);

      private:
        void follow(Nui::val const& event);

        MonacoModel model_;
        TextDocument::RawTextLines lines_;
        /** @brief The operations of the last edit Monaco was asked to apply, until its change event took them. */
        Nui::val pendingOperations_{Nui::val::undefined()};
        /** @brief The hook on the model's applyEdits, removed with the model. */
        Nui::val operationsSubscription_{Nui::val::undefined()};
        std::function<void()> onLinesLost_;
        std::function<void()> onLinesChange_;
        /** @brief Set while replaceSaved replaces the text, whose flush event the new lines need not follow. */
        bool replacing_{false};
    };
}
