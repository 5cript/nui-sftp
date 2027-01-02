#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace Documents
{
    /**
     * @brief Reads up to @p size bytes of the file at @p path.
     */
    std::expected<std::string, std::error_code> readBytes(std::filesystem::path const& path, std::uintmax_t size);

    /**
     * @brief Creates @p path, readable by its owner alone (POSIX), and writes @p bytes to it, up to the disk.
     */
    std::expected<void, std::error_code> writeOwnerOnly(std::filesystem::path const& path, std::string_view bytes);

    /**
     * @brief Creates the empty file @p path with the usual permissions of a new file, refused when something is there.
     *        A link whose target is missing gets the target made.
     */
    std::expected<void, std::error_code> createNewFile(std::filesystem::path const& path);
}
