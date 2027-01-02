#pragma once

#include <expected>
#include <filesystem>
#include <system_error>

namespace Utility
{
    /**
     * @brief Waits until the content of the file at @p path is on the disk, not only in the system's cache, so a
     *        power loss after a following rename cannot leave the renamed file empty. On macOS this asks the drive
     *        to empty its own cache too.
     */
    std::expected<void, std::error_code> flushToDisk(std::filesystem::path const& path);

    /**
     * @brief Waits until the entries of the directory at @p path, like a name a rename gave a file, are on the disk.
     *        Does nothing on Windows, where directories cannot be flushed and a flushed file is enough.
     */
    std::expected<void, std::error_code> flushDirectoryToDisk(std::filesystem::path const& path);
}
