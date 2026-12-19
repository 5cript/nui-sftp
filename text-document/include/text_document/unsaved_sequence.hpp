#pragma once

#include <ids/ids.hpp>

#include <functional>
#include <vector>

namespace TextDocument
{
    enum class UnsavedAnswer
    {
        Save,
        Discard,
        Cancel
    };

    /**
     * @brief What the unsaved sequence needs from the editor: the store's state, the question and the save.
     */
    struct UnsavedSequenceSteps
    {
        /** @brief Whether the document has unsaved changes now, false for an unknown one. */
        std::function<bool(Ids::DocumentId const&)> isUnsaved{};
        /** @brief Asks about the document and calls back with the answer, at most once. */
        std::function<void(Ids::DocumentId const&, std::function<void(UnsavedAnswer)>)> ask{};
        /**
         * @brief Saves the document and calls back with whether the save went through, or started when the way out
         *        waits for its saves itself.
         */
        std::function<void(Ids::DocumentId const&, std::function<void(bool saved)>)> save{};
        /** @brief Every document is answered: the way out goes ahead and closes @p discarded. */
        std::function<void(std::vector<Ids::DocumentId> discarded)> onAnswered{};
        /** @brief The sequence stopped at a Cancel or a failed save, the way out does not go ahead. Optional. */
        std::function<void()> onStopped{};
    };

    /**
     * @brief Asks about the unsaved documents of a way out, one at a time and in the given order (section 2.3 of the
     *        plan). Documents without unsaved changes by their turn are skipped. Save saves and waits for the answer
     *        of the save step; a document still unsaved afterwards, typed into while it was saved, is asked about
     *        again. A way out that waits for its saves itself answers the step once the save started and reports a
     *        document being saved as not unsaved, so it is not asked again. A failed save or Cancel stops the
     *        sequence: answers given before keep their effect, saved stays saved, nothing is discarded, onStopped is
     *        called instead of onAnswered.
     */
    void askAboutUnsaved(std::vector<Ids::DocumentId> documents, UnsavedSequenceSteps steps);
}
