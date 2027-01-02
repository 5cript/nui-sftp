#include <backend/existence_check.hpp>
#include <backend/sftp/remote_entry_lookup.hpp>

#include <utility>

RemoteEntryLookup::Listing const*
RemoteEntryLookup::listingFor(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path)
{
    const auto parent = path.parent();
    if (!parent)
        return nullptr;
    auto& directory = directories_[parent->value()];
    // Once: a directory that cannot be listed may still tell of its entries.
    if (++directory.lookups == remoteListingThreshold)
    {
        auto listed = fileSystem.inStrand(RemoteIo::ListDirectory{.path = *parent, .resolveLinks = false});
        if (listed)
        {
            auto& listing = directory.listing.emplace();
            listing.reserve(listed->size());
            for (auto& entry : *listed)
            {
                auto name = entry.name;
                listing.emplace(std::move(name), std::move(entry));
            }
        }
    }
    return directory.listing ? &*directory.listing : nullptr;
}

RemoteIo::OperationResult<RemoteIo::Lstat>
RemoteEntryLookup::find(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path)
{
    if (auto const* const listing = listingFor(fileSystem, path))
    {
        const auto name = path.filename();
        const auto found = name ? listing->find(std::string{name->view()}) : listing->end();
        if (found != listing->end())
            return found->second;
    }
    return fileSystem.inStrand(RemoteIo::Lstat{.path = path});
}

std::expected<bool, RemoteIo::RemoteError>
RemoteEntryLookup::isFree(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path)
{
    if (auto const* const listing = listingFor(fileSystem, path))
    {
        const auto name = path.filename();
        return name && !listing->contains(std::string{name->view()});
    }
    const auto found = fileSystem.inStrand(RemoteIo::Lstat{.path = path});
    if (found)
        return false;
    if (RemoteIo::isMissing(found.error()))
        return true;
    return std::unexpected(found.error());
}
