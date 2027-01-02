#pragma once

#include <ids/ids.hpp>

#include <optional>
#include <vector>

namespace TextDocument
{
    /**
     * @brief The documents open in the editor in the order they were opened, the session slot each belongs to and
     *        whether it has unsaved changes. What every way out of a document, a session or the application asks.
     */
    class OpenDocuments
    {
      public:
        /**
         * @param owner The tab id of the session slot the document was opened from.
         * @return False when @p id is open already.
         */
        bool add(Ids::DocumentId const& id, int owner);

        /**
         * @return False for an unknown document.
         */
        bool remove(Ids::DocumentId const& id);

        /**
         * @return False for an unknown document.
         */
        bool setUnsaved(Ids::DocumentId const& id, bool unsaved);

        /**
         * @brief Whether @p id has unsaved changes, false for an unknown document.
         */
        bool isUnsaved(Ids::DocumentId const& id) const;

        /**
         * @brief The documents with unsaved changes, in the order they were opened.
         */
        std::vector<Ids::DocumentId> unsavedDocuments() const;

        /**
         * @brief The documents of @p owner with unsaved changes, in the order they were opened.
         */
        std::vector<Ids::DocumentId> unsavedDocuments(int owner) const;

        /**
         * @brief Every document, in the order they were opened.
         */
        std::vector<Ids::DocumentId> documents() const;

        /**
         * @brief The documents of @p owner, in the order they were opened.
         */
        std::vector<Ids::DocumentId> documentsOf(int owner) const;

        std::optional<int> ownerOf(Ids::DocumentId const& id) const;

      private:
        struct Entry
        {
            Ids::DocumentId id;
            int owner{0};
            bool unsaved{false};
        };

        std::vector<Entry>::iterator find(Ids::DocumentId const& id);
        std::vector<Entry>::const_iterator find(Ids::DocumentId const& id) const;

        template <typename PredicateT>
        std::vector<Ids::DocumentId> idsWhere(PredicateT const& predicate) const;

        std::vector<Entry> entries_{};
    };
}
