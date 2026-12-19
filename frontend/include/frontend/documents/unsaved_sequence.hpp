#pragma once

#include <ids/ids.hpp>

#include <functional>
#include <vector>

class ConfirmDialog;

namespace Documents
{
    class DocumentStore;

    /**
     * @brief A way out that asks about unsaved documents: where they are, how to show them and what follows.
     */
    struct UnsavedSequenceParams
    {
        /** @brief Must outlive the sequence, as the application's store does. */
        DocumentStore* store = nullptr;
        /** @brief Asks the questions. Must outlive the sequence, as the application's dialog does. */
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief The documents to ask about, in this order. Those without unsaved changes by their turn are skipped.
         */
        std::vector<Ids::DocumentId> documents{};
        /**
         * @brief Whether Save waits for the save before the next question. Without, it goes on once the save started,
         *        a save refused at once stops it, and documents being saved or reloaded are not asked about: the way
         *        out waits for them itself.
         */
        bool waitForSaves{true};
        /**
         * @brief Asked before each question and after each wait for a save or reload: false stops the sequence there
         *        as a Cancel would, without showing or asking. Optional; it returns a value, so watch the lifetime of
         *        its owner in it.
         */
        std::function<bool()> stillAsking{};
        /**
         * @brief Told true when a question about a document opens, false once it is answered. Optional, guard it like
         *        show.
         */
        std::function<void(bool shown)> onQuestion{};
        /**
         * @brief Brings the tab of a document to the front before it is asked about. Called after saves too, so guard
         *        it when its owner can go meanwhile.
         */
        std::function<void(Ids::DocumentId const&)> show{};
        /**
         * @brief Every document is answered: the way out goes ahead and closes @p discarded. Not called when it
         *        stops at a Cancel or at a save that fails or ends in a conflict, which its tab then shows. Guard it
         *        like show.
         */
        std::function<void(std::vector<Ids::DocumentId> discarded)> onAnswered{};
        /**
         * @brief The way out stopped at a Cancel or at a failed save, it does not go ahead. Optional, guard it like
         *        show.
         */
        std::function<void()> onStopped{};
        /**
         * @brief A save the way out made or waited for failed or ended in a conflict for @p id, onStopped follows.
         *        Optional, guard it like show.
         */
        std::function<void(Ids::DocumentId const& id)> onSaveFailed{};
    };

    /**
     * @brief Asks about the unsaved documents of a way out, one at a time: Save (saves, waits unless waitForSaves is
     *        false), Discard or Cancel (TextDocument::askAboutUnsaved, with the confirm dialog and the store). A
     *        document whose save or reload is under way by its turn is shown and not asked about until that ended: a
     *        failure stops the way out with its banner, changes left are asked about, else it counts as answered.
     */
    void askAboutUnsaved(UnsavedSequenceParams params);
}
