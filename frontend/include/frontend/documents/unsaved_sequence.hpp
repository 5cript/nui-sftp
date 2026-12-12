#pragma once

#include <ids/ids.hpp>

#include <functional>
#include <vector>

class ConfirmDialog;

namespace Documents
{
    class DocumentStore;

    struct UnsavedSequenceParams
    {
        DocumentStore* store = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief The documents to ask about, in this order. Those without unsaved changes by their turn are skipped. */
        std::vector<Ids::DocumentId> documents{};
        /** @brief Brings the tab of a document to the front before it is asked about. */
        std::function<void(Ids::DocumentId const&)> show{};
        /**
         * @brief Every document is answered: the way out goes ahead and closes @p discarded. Not called when it
         *        stops at a Cancel or at a save that fails or ends in a conflict, which its tab then shows.
         */
        std::function<void(std::vector<Ids::DocumentId> discarded)> onAnswered{};
    };

    /**
     * @brief Asks about the unsaved documents of a way out, one at a time: Save (saves and waits), Discard or Cancel.
     *        Answers given before a stop keep their effect, saved stays saved, nothing is discarded.
     */
    void askAboutUnsaved(UnsavedSequenceParams params);
}
