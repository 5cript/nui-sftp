#include <utility/hard_link.hpp>

#ifdef _WIN32
#    include <utility/link_safe_remove.hpp>
#else
#    include <sys/stat.h>

#    include <cerrno>
#endif

namespace Utility
{
#ifdef _WIN32
    std::expected<bool, std::error_code>
    areHardLinksOfOneFile(std::filesystem::path const& path, std::filesystem::path const& other)
    {
        std::error_code error{};
        for (auto const& each : {path, other})
        {
            const auto kind = noFollowKindOf(each, error);
            if (error)
                return std::unexpected(error);
            if (kind != NoFollowKind::Other)
                return false;
        }
        const bool isSame = std::filesystem::equivalent(path, other, error);
        const auto names = error ? 0u : std::filesystem::hard_link_count(path, error);
        if (error)
            return std::unexpected(error);
        return isSame && names >= 2u;
    }
#else
    std::expected<bool, std::error_code>
    areHardLinksOfOneFile(std::filesystem::path const& path, std::filesystem::path const& other)
    {
        struct stat status{};
        struct stat otherStatus{};
        if (::lstat(path.c_str(), &status) != 0 || ::lstat(other.c_str(), &otherStatus) != 0)
            return std::unexpected(std::error_code{errno, std::generic_category()});
        return !S_ISDIR(status.st_mode) && status.st_dev == otherStatus.st_dev && status.st_ino == otherStatus.st_ino &&
            status.st_nlink >= 2u;
    }
#endif

    std::expected<bool, std::error_code> hasOtherNames(std::filesystem::path const& path)
    {
        std::error_code error{};
        const auto status = std::filesystem::symlink_status(path, error);
        if (status.type() == std::filesystem::file_type::none)
            return std::unexpected(error);
        if (!std::filesystem::is_regular_file(status))
            return false;
        error.clear();
        const auto names = std::filesystem::hard_link_count(path, error);
        if (error)
            return std::unexpected(error);
        return names >= 2u;
    }
}
