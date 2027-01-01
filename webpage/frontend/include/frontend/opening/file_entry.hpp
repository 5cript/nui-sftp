#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace NuiSftpPage::Opening
{
    enum class Side : std::size_t
    {
        Local,
        Remote
    };

    constexpr Side opposite(Side side)
    {
        return side == Side::Local ? Side::Remote : Side::Local;
    }

    /**
     * @brief The directory a side shows.
     */
    constexpr char const* directoryOf(Side side)
    {
        return side == Side::Local ? "/home/demo/website" : "/var/www/website";
    }

    enum class FileKind
    {
        Folder,
        Page,
        Other
    };

    struct FileEntry
    {
        std::string name;
        std::int64_t size;
        FileKind kind = FileKind::Other;
        /**
         * @brief How many files a transfer of it has, more than one for a folder.
         */
        int fileCount = 1;
    };
}
