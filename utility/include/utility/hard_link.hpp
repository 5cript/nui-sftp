#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <system_error>

namespace Utility
{
    /**
     * @brief Whether @p path and @p other name the same file or link, which has at least two names. Links are not
     *        followed. Two spellings of one name are not told apart from two names, the directories have to differ.
     */
    std::expected<bool, std::error_code>
    areHardLinksOfOneFile(std::filesystem::path const& path, std::filesystem::path const& other);

    /**
     * @brief Which item a path leads to, whatever its name.
     */
    struct ItemIdentity
    {
        std::uint64_t device{0};
        std::uint64_t item{0};

        bool operator==(ItemIdentity const&) const = default;
    };

    /**
     * @brief The identity of what is at @p path. A link counts as itself.
     */
    std::expected<ItemIdentity, std::error_code> identityNoFollow(std::filesystem::path const& path);

    /**
     * @brief Whether the file at @p path has another name as well, so that writing to it changes what is there too.
     *        False for a link, a directory and when nothing is there.
     */
    std::expected<bool, std::error_code> hasOtherNames(std::filesystem::path const& path);
}
