#pragma once

#include <paths/remote_path.hpp>
#include <remote_io/remote_file_system.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>

/**
 * @brief Looks up single entries on a server. Once many entries of a directory were asked for it lists the directory,
 *        which answers for the others without a round trip each. It does not hear of later changes there. Everything
 *        runs on the processing thread of the file system.
 */
class RemoteEntryLookup
{
  public:
    /**
     * @brief The attributes of @p path itself, not of what a link leads to.
     */
    RemoteIo::OperationResult<RemoteIo::Lstat>
    find(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path);

    /**
     * @brief Whether nothing is at @p path. Unlike find() it trusts a listing without the name, also where the server
     *        takes another one for the same.
     */
    std::expected<bool, RemoteIo::RemoteError>
    isFree(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path);

  private:
    using Listing = std::unordered_map<std::string, RemoteIo::FileInformation>;

    struct Directory
    {
        std::size_t lookups{0u};
        /** @brief Nothing before the directory was listed, and when that failed. */
        std::optional<Listing> listing{};
    };

    /**
     * @brief The listing of the directory @p path lies in, nothing while a lookup is cheaper.
     */
    Listing const* listingFor(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path);

    std::unordered_map<std::string, Directory> directories_{};
};
