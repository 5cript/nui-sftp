#pragma once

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
     * @brief Whether the file at @p path has another name as well, so that writing to it changes what is there too.
     *        False for a link, a directory and when nothing is there.
     */
    std::expected<bool, std::error_code> hasOtherNames(std::filesystem::path const& path);
}
