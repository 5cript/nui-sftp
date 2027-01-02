#include <utility/hard_link.hpp>

#ifdef _WIN32
#    include <utility/link_safe_remove.hpp>

#    include <memory>

#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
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

    std::expected<ItemIdentity, std::error_code> identityNoFollow(std::filesystem::path const& path)
    {
        const auto lastError = []()
        {
            return std::unexpected(std::error_code{static_cast<int>(::GetLastError()), std::system_category()});
        };
        // Backup semantics open directories too.
        HANDLE const opened = ::CreateFileW(
            path.c_str(),
            0,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr
        );
        if (opened == INVALID_HANDLE_VALUE)
            return lastError();
        const auto handle = std::unique_ptr<void, decltype(&::CloseHandle)>{opened, &::CloseHandle};
        BY_HANDLE_FILE_INFORMATION information{};
        if (::GetFileInformationByHandle(handle.get(), &information) == 0)
            return lastError();
        return ItemIdentity{
            .device = information.dwVolumeSerialNumber,
            .item = (static_cast<std::uint64_t>(information.nFileIndexHigh) << 32u) | information.nFileIndexLow,
        };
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

    std::expected<ItemIdentity, std::error_code> identityNoFollow(std::filesystem::path const& path)
    {
        struct stat status{};
        if (::lstat(path.c_str(), &status) != 0)
            return std::unexpected(std::error_code{errno, std::generic_category()});
        return ItemIdentity{
            .device = static_cast<std::uint64_t>(status.st_dev),
            .item = static_cast<std::uint64_t>(status.st_ino),
        };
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
