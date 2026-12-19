#include <text_document/unsaved_sequence.hpp>

#include <cstddef>
#include <memory>
#include <utility>

namespace TextDocument
{
    namespace
    {
        struct Sequence
        {
            std::vector<Ids::DocumentId> documents;
            UnsavedSequenceSteps steps;
            std::size_t next{0u};
            std::vector<Ids::DocumentId> discarded{};
        };

        void askNext(std::shared_ptr<Sequence> const& sequence);

        void stop(Sequence const& sequence)
        {
            if (sequence.steps.onStopped)
                sequence.steps.onStopped();
        }

        void answer(std::shared_ptr<Sequence> const& sequence, UnsavedAnswer given)
        {
            auto const& id = sequence->documents[sequence->next];
            switch (given)
            {
                case UnsavedAnswer::Discard:
                    sequence->discarded.push_back(id);
                    ++sequence->next;
                    return askNext(sequence);
                case UnsavedAnswer::Save:
                    // The same document again: skipped when the save left it clean, asked again when not.
                    return sequence->steps.save(
                        id,
                        [sequence](bool saved)
                        {
                            if (saved)
                                return askNext(sequence);
                            stop(*sequence);
                        }
                    );
                case UnsavedAnswer::Cancel:
                    return stop(*sequence);
            }
        }

        void askNext(std::shared_ptr<Sequence> const& sequence)
        {
            while (
                sequence->next < sequence->documents.size() &&
                !sequence->steps.isUnsaved(sequence->documents[sequence->next])
            )
            {
                ++sequence->next;
            }
            if (sequence->next == sequence->documents.size())
                return sequence->steps.onAnswered(std::move(sequence->discarded));
            sequence->steps.ask(
                sequence->documents[sequence->next],
                [sequence](UnsavedAnswer given)
                {
                    answer(sequence, given);
                }
            );
        }
    }

    void askAboutUnsaved(std::vector<Ids::DocumentId> documents, UnsavedSequenceSteps steps)
    {
        askNext(std::make_shared<Sequence>(Sequence{.documents = std::move(documents), .steps = std::move(steps)}));
    }
}
