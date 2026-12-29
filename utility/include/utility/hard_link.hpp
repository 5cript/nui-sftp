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
}
