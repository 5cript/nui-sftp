#include <frontend/documents/raw_text_model.hpp>
#include <frontend/monaco_glue.hpp>
#include <log/log.hpp>
#include <text_document/escape_codec.hpp>

#include <nui/frontend/utility/functions.hpp>

#include <cstddef>
#include <utility>
#include <vector>

namespace Documents
{
    namespace
    {
        using MonacoGlue::codeEditorUtility;
        using MonacoGlue::isSet;

        std::size_t sizeOf(Nui::val const& value)
        {
            return value["length"].as<std::size_t>();
        }

        std::string textOf(Nui::val const& value)
        {
            return isSet(value) ? value.as<std::string>() : std::string{};
        }

        TextDocument::ChangeKind kindOf(Nui::val const& event)
        {
            if (event["isFlush"].as<bool>())
                return TextDocument::ChangeKind::Flush;
            // setEOL, from a formatter or the model service: a Raw text model must keep LF.
            if (event["isEolChange"].as<bool>())
                return TextDocument::ChangeKind::LineBreakChange;
            if (event["isUndoing"].as<bool>())
                return TextDocument::ChangeKind::Undo;
            if (event["isRedoing"].as<bool>())
                return TextDocument::ChangeKind::Redo;
            return TextDocument::ChangeKind::Edit;
        }

        std::vector<TextDocument::ModelChange> changesOf(Nui::val const& event)
        {
            const auto changes = event["changes"];
            const auto count = sizeOf(changes);
            std::vector<TextDocument::ModelChange> result;
            result.reserve(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                const auto change = changes[index];
                const auto range = change["range"];
                result.push_back(
                    TextDocument::ModelChange{
                        .startLine = range["startLineNumber"].as<std::size_t>(),
                        .startColumn = range["startColumn"].as<std::size_t>(),
                        .endLine = range["endLineNumber"].as<std::size_t>(),
                        .rangeOffset = change["rangeOffset"].as<std::size_t>(),
                        .rangeLength = change["rangeLength"].as<std::size_t>(),
                        .text = textOf(change["text"]),
                    }
                );
            }
            return result;
        }

        std::vector<TextDocument::EditOperation> operationsOf(Nui::val const& operations)
        {
            const auto count = sizeOf(operations);
            std::vector<TextDocument::EditOperation> result;
            result.reserve(count);
            for (std::size_t index = 0; index < count; ++index)
            {
                const auto operation = operations[index];
                const auto range = operation["range"];
                result.push_back(
                    TextDocument::EditOperation{
                        .startLine = range["startLineNumber"].as<std::size_t>(),
                        .startColumn = range["startColumn"].as<std::size_t>(),
                        .endLine = range["endLineNumber"].as<std::size_t>(),
                        .text = textOf(operation["text"]),
                    }
                );
            }
            return result;
        }
    }

    RawTextModel::RawTextModel(
        TextDocument::SplitText split,
        TextDocument::LineEnding defaultEnding,
        std::string const& language,
        std::function<void(bool dirty)> onDirtyChange,
        std::function<void()> onLinesLost,
        std::function<void()> onLinesChange
    )
        : model_{
              split.text,
              language,
              TextDocument::LineEnding::Lf,
              std::move(onDirtyChange),
              {},
              [this](Nui::val const& event)
              {
                  follow(event);
              },
          }
        , lines_{split.text, std::move(split.endings), defaultEnding, static_cast<std::uint64_t>(model_.version())}
        , onLinesLost_{std::move(onLinesLost)}
        , onLinesChange_{std::move(onLinesChange)}
    {
        operationsSubscription_ = codeEditorUtility().call<Nui::val>(
            "onEditOperations",
            model_.handle(),
            Nui::bind(
                // Null after an edit that made no change event.
                [this](Nui::val const& operations)
                {
                    pendingOperations_ = operations;
                },
                std::placeholders::_1
            )
        );
    }

    RawTextModel::~RawTextModel()
    {
        operationsSubscription_.call<void>("dispose");
    }

    MonacoModel& RawTextModel::model()
    {
        return model_;
    }

    MonacoModel const& RawTextModel::model() const
    {
        return model_;
    }

    std::optional<std::string> RawTextModel::bytes(bool byteOrderMark) const
    {
        if (!lines_.tracking())
            return std::nullopt;
        const auto joined = TextDocument::joinLines(model_.text(), lines_.endings());
        if (!joined)
            return std::nullopt;
        return TextDocument::encodeEscaped(*joined, byteOrderMark);
    }

    void RawTextModel::replaceSaved(TextDocument::SplitText split, TextDocument::LineEnding defaultEnding)
    {
        replacing_ = true;
        model_.replaceSaved(split.text, TextDocument::LineEnding::Lf);
        replacing_ = false;
        lines_ = TextDocument::RawTextLines{
            split.text, std::move(split.endings), defaultEnding, static_cast<std::uint64_t>(model_.version())
        };
        if (onLinesChange_)
            onLinesChange_();
    }

    TextDocument::RawTextLines const& RawTextModel::lines() const
    {
        return lines_;
    }

    RawTextFacts RawTextModel::facts() const
    {
        if (!lines_.tracking())
            return RawTextFacts{.endingCounts = std::nullopt, .escapedCount = lines_.escapedCount()};
        // While tracking, the table has as many lines as the model.
        return RawTextFacts{
            .endingCounts = lines_.endingCounts(),
            .escapedCount = lines_.escapedCount(),
            .ambiguousLines = lines_.ambiguousLines(
                [this](std::size_t line)
                {
                    return model_.handle().call<std::size_t>("getLineLength", line) == 0u;
                }
            ),
        };
    }

    void RawTextModel::defaultEnding(TextDocument::LineEnding ending)
    {
        lines_.defaultEnding(ending);
    }

    void RawTextModel::follow(Nui::val const& event)
    {
        auto operations = std::exchange(pendingOperations_, Nui::val::undefined());
        if (replacing_)
            return;
        const auto wasTracking = lines_.tracking();
        TextDocument::ModelChangeEvent change{
            .changes = changesOf(event),
            .kind = kindOf(event),
            .version = static_cast<std::uint64_t>(model_.version()),
            .lineCount = model_.handle().call<std::size_t>("getLineCount"),
        };
        // Monaco merges a thousand or more operations into one change; only the operations tell the line breaks
        // that were there from those it inserted. RawTextLines decides which to take, this only spares converting
        // the operations when they cannot be taken.
        const auto merged = change.kind == TextDocument::ChangeKind::Edit && isSet(operations) &&
            sizeOf(operations) > change.changes.size();
        const auto edits = merged ? operationsOf(operations) : std::vector<TextDocument::EditOperation>{};
        if (!lines_.accept(change, edits) && wasTracking)
        {
            Log::error("The line endings of a Raw text document lost track of its text, it can no longer be saved");
            if (onLinesLost_)
                onLinesLost_();
        }
        if (onLinesChange_)
            onLinesChange_();
    }
}
