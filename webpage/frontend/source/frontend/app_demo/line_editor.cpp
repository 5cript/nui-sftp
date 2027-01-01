#include <frontend/app_demo/line_editor.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr char controlA = '\x01';
        constexpr char controlC = '\x03';
        constexpr char controlD = '\x04';
        constexpr char controlE = '\x05';
        constexpr char backspace = '\x08';
        constexpr char tabulator = '\x09';
        constexpr char controlK = '\x0B';
        constexpr char controlL = '\x0C';
        constexpr char controlU = '\x15';
        constexpr char controlW = '\x17';
        constexpr char escape = '\x1B';
        constexpr char deleteKey = '\x7F';

        bool isContinuationByte(char byte)
        {
            return (static_cast<unsigned char>(byte) & 0xC0u) == 0x80u;
        }

        std::size_t previousPosition(std::string const& text, std::size_t position)
        {
            if (position == 0u)
                return 0u;
            --position;
            while (position > 0u && isContinuationByte(text[position]))
                --position;
            return position;
        }

        std::size_t nextPosition(std::string const& text, std::size_t position)
        {
            if (position >= text.size())
                return text.size();
            ++position;
            while (position < text.size() && isContinuationByte(text[position]))
                ++position;
            return position;
        }

        std::size_t characters(std::string_view text)
        {
            return text.size() - static_cast<std::size_t>(std::ranges::count_if(text, isContinuationByte));
        }

        std::string commonPrefix(std::vector<std::string> const& texts)
        {
            auto prefix = texts.front();
            for (auto const& text : texts)
            {
                const auto end = std::ranges::mismatch(prefix, text).in1;
                prefix.erase(end, prefix.end());
            }
            return prefix;
        }
    }

    LineEditor::LineEditor(Callbacks callbacks)
        : callbacks_{std::move(callbacks)}
    {}

    void LineEditor::prompt(std::string text, std::size_t visibleLength)
    {
        prompt_ = std::move(text);
        promptLength_ = visibleLength;
    }

    void LineEditor::columns(std::size_t count)
    {
        columns_ = std::max<std::size_t>(count, 1u);
    }

    bool LineEditor::hasText() const
    {
        return !line_.empty();
    }

    std::vector<std::string> const& LineEditor::history() const
    {
        return history_;
    }

    void LineEditor::clearHistory()
    {
        history_.clear();
        historyIndex_ = 0u;
    }

    std::string LineEditor::input(std::string_view bytes)
    {
        std::string output{};
        std::string plain{};
        const auto insertPlain = [this, &output, &plain]()
        {
            if (!plain.empty())
                output += insert(std::exchange(plain, {}));
        };
        for (const auto byte : bytes)
        {
            if (escapeState_ == EscapeState::Started)
            {
                escapeParameters_.clear();
                escapeState_ = byte == '[' || byte == 'O' ? EscapeState::Sequence : EscapeState::None;
            }
            else if (escapeState_ == EscapeState::Sequence)
            {
                if ((byte >= '0' && byte <= '9') || byte == ';')
                {
                    escapeParameters_.push_back(byte);
                    continue;
                }
                escapeState_ = EscapeState::None;
                output += escapeSequence(byte);
            }
            else if (static_cast<unsigned char>(byte) < 0x20u || byte == deleteKey)
            {
                insertPlain();
                output += control(byte);
            }
            else
                plain.push_back(byte);
        }
        insertPlain();
        return output;
    }

    std::string LineEditor::control(char byte)
    {
        switch (byte)
        {
            case escape:
                escapeState_ = EscapeState::Started;
                return {};
            case '\r':
            case '\n':
                return finishLine();
            case deleteKey:
            case backspace:
                return erase(previousPosition(line_, cursor_), cursor_);
            case tabulator:
                return complete();
            case controlA:
                return moveTo(0u);
            case controlE:
                return moveTo(line_.size());
            case controlU:
                return erase(0u, cursor_);
            case controlK:
                return erase(cursor_, line_.size());
            case controlW:
            {
                const auto lastLetter = line_.find_last_not_of(' ', cursor_ == 0u ? 0u : cursor_ - 1u);
                const auto space = lastLetter == std::string::npos ? std::string::npos : line_.rfind(' ', lastLetter);
                return erase(space == std::string::npos ? 0u : space + 1u, cursor_);
            }
            case controlL:
                return "\x1b[H\x1b[2J" + prompt_ + line_ + (cursor_ == line_.size() ? "" : redraw(line_.size()));
            case controlC:
            {
                line_.clear();
                cursor_ = 0u;
                historyIndex_ = history_.size();
                return "^C\r\n" + callbacks_.onInterrupt();
            }
            case controlD:
                if (line_.empty())
                    return callbacks_.onEndOfInput();
                return erase(cursor_, nextPosition(line_, cursor_));
            default:
                return {};
        }
    }

    std::string LineEditor::escapeSequence(char final)
    {
        switch (final)
        {
            case 'A':
                return recall(-1);
            case 'B':
                return recall(1);
            case 'C':
                return moveTo(nextPosition(line_, cursor_));
            case 'D':
                return moveTo(previousPosition(line_, cursor_));
            case 'H':
                return moveTo(0u);
            case 'F':
                return moveTo(line_.size());
            case '~':
                if (escapeParameters_ == "3")
                    return erase(cursor_, nextPosition(line_, cursor_));
                return {};
            default:
                return {};
        }
    }

    std::string LineEditor::insert(std::string_view text)
    {
        const auto drawnCursor = cursor_;
        line_.insert(cursor_, text);
        cursor_ += text.size();
        if (cursor_ == line_.size())
            return std::string{text};
        return redraw(drawnCursor);
    }

    std::string LineEditor::erase(std::size_t from, std::size_t to)
    {
        if (from >= to)
            return "\a";
        const auto drawnCursor = cursor_;
        const auto isLastCharacter = to == line_.size() && cursor_ == to && from == previousPosition(line_, to);
        line_.erase(from, to - from);
        cursor_ = from;
        const auto column = (promptLength_ + characters(std::string_view{line_}.substr(0u, cursor_))) % columns_;
        if (isLastCharacter && column != columns_ - 1u)
            return "\b\x1b[K";
        return redraw(drawnCursor);
    }

    std::string LineEditor::moveTo(std::size_t position)
    {
        if (position == cursor_)
            return {};
        return redraw(std::exchange(cursor_, position));
    }

    std::string LineEditor::replaceLine(std::string text)
    {
        // A longer line may have been drawn, everything from its first row on is cleared.
        const auto drawnCursor = std::exchange(cursor_, 0u);
        auto output = redraw(drawnCursor);
        line_ = std::move(text);
        cursor_ = line_.size();
        output += redraw(0u);
        return output;
    }

    std::string LineEditor::recall(int direction)
    {
        const auto target = static_cast<std::ptrdiff_t>(historyIndex_) + direction;
        if (target < 0 || target > static_cast<std::ptrdiff_t>(history_.size()))
            return "\a";
        historyIndex_ = static_cast<std::size_t>(target);
        return replaceLine(historyIndex_ == history_.size() ? std::string{} : history_[historyIndex_]);
    }

    std::string LineEditor::complete()
    {
        const auto before = line_.substr(0u, cursor_);
        const auto completions = callbacks_.completionsOf(before);
        if (completions.empty())
            return "\a";
        const auto lastSpace = before.rfind(' ');
        const auto word = lastSpace == std::string::npos ? before : before.substr(lastSpace + 1u);
        const auto common = commonPrefix(completions);
        if (common.size() > word.size())
            return insert(common.substr(word.size()) + (completions.size() == 1u && !common.ends_with('/') ? " " : ""));
        if (completions.size() == 1u)
            return {};
        std::string listed{"\r\n"};
        for (auto const& completion : completions)
            listed += completion + "  ";
        return listed + "\r\n" + prompt_ + line_ + (cursor_ == line_.size() ? "" : redraw(line_.size()));
    }

    std::string LineEditor::finishLine()
    {
        const auto line = std::exchange(line_, {});
        cursor_ = 0u;
        if (line.find_first_not_of(' ') != std::string::npos && (history_.empty() || history_.back() != line))
            history_.push_back(line);
        historyIndex_ = history_.size();
        return "\r\n" + callbacks_.onLine(line);
    }

    std::string LineEditor::redraw(std::size_t drawnCursor) const
    {
        const auto cellsTo = [this](std::size_t position)
        {
            return promptLength_ + characters(std::string_view{line_}.substr(0u, std::min(position, line_.size())));
        };
        std::string output{};
        const auto drawnRow = cellsTo(drawnCursor) / columns_;
        if (drawnRow != 0u)
            output += fmt::format("\x1b[{}A", drawnRow);
        output += "\r\x1b[J" + prompt_ + line_;
        const auto end = cellsTo(line_.size());
        const auto target = cellsTo(cursor_);
        // At the right edge the terminal stays in the row until the next character.
        const auto endRow = end == 0u ? 0u : (end - 1u) / columns_;
        if (target == end)
            return output;
        if (const auto rows = endRow - target / columns_; rows != 0u)
            output += fmt::format("\x1b[{}A", rows);
        output += "\r";
        if (const auto column = target % columns_; column != 0u)
            output += fmt::format("\x1b[{}C", column);
        return output;
    }
}
