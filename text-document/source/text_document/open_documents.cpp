#include <text_document/open_documents.hpp>

#include <algorithm>

namespace TextDocument
{
    std::vector<OpenDocuments::Entry>::iterator OpenDocuments::find(Ids::DocumentId const& id)
    {
        return std::ranges::find(entries_, id, &Entry::id);
    }

    std::vector<OpenDocuments::Entry>::const_iterator OpenDocuments::find(Ids::DocumentId const& id) const
    {
        return std::ranges::find(entries_, id, &Entry::id);
    }

    template <typename PredicateT>
    std::vector<Ids::DocumentId> OpenDocuments::idsWhere(PredicateT const& predicate) const
    {
        std::vector<Ids::DocumentId> ids{};
        for (auto const& entry : entries_)
        {
            if (predicate(entry))
                ids.push_back(entry.id);
        }
        return ids;
    }

    bool OpenDocuments::add(Ids::DocumentId const& id, int owner)
    {
        if (find(id) != entries_.end())
            return false;
        entries_.push_back(Entry{.id = id, .owner = owner});
        return true;
    }

    bool OpenDocuments::remove(Ids::DocumentId const& id)
    {
        const auto entry = find(id);
        if (entry == entries_.end())
            return false;
        entries_.erase(entry);
        return true;
    }

    bool OpenDocuments::setUnsaved(Ids::DocumentId const& id, bool unsaved)
    {
        const auto entry = find(id);
        if (entry == entries_.end())
            return false;
        entry->unsaved = unsaved;
        return true;
    }

    bool OpenDocuments::isUnsaved(Ids::DocumentId const& id) const
    {
        const auto entry = find(id);
        return entry != entries_.end() && entry->unsaved;
    }

    std::vector<Ids::DocumentId> OpenDocuments::unsavedDocuments() const
    {
        return idsWhere(
            [](Entry const& entry)
            {
                return entry.unsaved;
            }
        );
    }

    std::vector<Ids::DocumentId> OpenDocuments::unsavedDocuments(int owner) const
    {
        return idsWhere(
            [owner](Entry const& entry)
            {
                return entry.unsaved && entry.owner == owner;
            }
        );
    }

    std::vector<Ids::DocumentId> OpenDocuments::documents() const
    {
        return idsWhere(
            [](Entry const&)
            {
                return true;
            }
        );
    }

    std::vector<Ids::DocumentId> OpenDocuments::documentsOf(int owner) const
    {
        return idsWhere(
            [owner](Entry const& entry)
            {
                return entry.owner == owner;
            }
        );
    }

    std::optional<int> OpenDocuments::ownerOf(Ids::DocumentId const& id) const
    {
        const auto entry = find(id);
        if (entry == entries_.end())
            return std::nullopt;
        return entry->owner;
    }
}
