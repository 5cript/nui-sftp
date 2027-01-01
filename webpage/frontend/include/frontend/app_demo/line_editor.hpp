#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief The input line of a shell: takes the keys of a terminal and answers with what the terminal shows.
     */
    class LineEditor
    {
      public:
        struct Callbacks
        {
            /** @brief Runs a finished line, returns its output with the next prompt. */
            std::function<std::string(std::string const&)> onLine{};
            /** @brief Ctrl+C, returns the output that follows the "^C". */
            std::function<std::string()> onInterrupt{};
            /** @brief Ctrl+D on an empty line. */
            std::function<std::string()> onEndOfInput{};
            /** @brief Every completion of the last word of the text. */
            std::function<std::vector<std::string>(std::string const&)> completionsOf{};
        };

        explicit LineEditor(Callbacks callbacks);

        /**
         * @brief Takes what was typed or pasted.
         *
         * @return What the terminal has to write.
         */
        std::string input(std::string_view bytes);

        /**
         * @brief Sets the prompt, needed to draw the line again.
         *
         * @param visibleLength Its length without the colours.
         */
        void prompt(std::string text, std::size_t visibleLength);

        void columns(std::size_t count);

        std::vector<std::string> const& history() const;
        void clearHistory();

        /** @brief Something was typed that was not sent yet. */
        bool hasText() const;

      private:
        enum class EscapeState
        {
            None,
            Started,
            Sequence,
        };

        std::string control(char byte);
        std::string escapeSequence(char final);
        std::string insert(std::string_view text);
        std::string erase(std::size_t from, std::size_t to);
        std::string moveTo(std::size_t position);
        std::string replaceLine(std::string text);
        std::string recall(int direction);
        std::string complete();
        std::string finishLine();

        /** @brief Draws the line again. The cursor of the terminal is at the position @p drawnCursor of it. */
        std::string redraw(std::size_t drawnCursor) const;

        Callbacks callbacks_;
        std::string prompt_{};
        std::size_t promptLength_{0u};
        std::size_t columns_{80u};
        std::string line_{};
        std::size_t cursor_{0u};
        std::vector<std::string> history_{};
        std::size_t historyIndex_{0u};
        EscapeState escapeState_{EscapeState::None};
        std::string escapeParameters_{};
    };
}
