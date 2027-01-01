#include <utility/rename.hpp>
#include <utility/hard_link.hpp>

#ifdef _WIN32
#    include <windows.h>

#    include <optional>
#    include <string>
#    include <string_view>
#else
#    include <cerrno>
#    include <cstdio>
#    include <fcntl.h>
#    include <unistd.h>
#endif

namespace Utility
{
    namespace
    {
#ifndef _WIN32
        std::error_code lastErrno()
        {
            return std::error_code{errno, std::generic_category()};
        }
#endif
    }

    namespace Detail
    {
        bool isNoReplaceUnsupported(std::error_code error)
        {
            return error == std::errc::invalid_argument || error == std::errc::function_not_supported ||
                error == std::errc::operation_not_supported || error == std::errc::not_supported ||
                error == std::errc::operation_not_permitted;
        }

        std::expected<void, std::error_code>
        renameByLink(std::filesystem::path const& from, std::filesystem::path const& to)
        {
            std::error_code error{};
            std::filesystem::create_hard_link(from, to, error);
            if (error)
                return std::unexpected(error);
            // Never undone: the old name may be gone despite the error, the new one would be the last.
            std::filesystem::remove(from, error);
            if (error)
                return std::unexpected(error);
            return {};
        }

        std::expected<void, std::error_code>
        renameUnlessExists(std::filesystem::path const& from, std::filesystem::path const& to)
        {
            std::error_code error{};
            const auto status = std::filesystem::symlink_status(to, error);
            if (status.type() == std::filesystem::file_type::none)
                return std::unexpected(error);
            if (std::filesystem::exists(status))
                return std::unexpected(std::make_error_code(std::errc::file_exists));
            error.clear();
            std::filesystem::rename(from, to, error);
            if (error)
                return std::unexpected(error);
            return {};
        }
    }

    std::expected<void, std::error_code> renameNoReplace(std::filesystem::path const& from, std::filesystem::path const& to)
    {
#if defined(_WIN32)
        if (::MoveFileExW(from.c_str(), to.c_str(), 0) == 0)
        {
            const auto error = ::GetLastError();
            if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
                return std::unexpected(std::make_error_code(std::errc::file_exists));
            return std::unexpected(std::error_code{static_cast<int>(error), std::system_category()});
        }
        return {};
#elif defined(__APPLE__)
        if (::renamex_np(from.c_str(), to.c_str(), RENAME_EXCL) == 0)
            return {};
        if (const auto error = lastErrno(); !Detail::isNoReplaceUnsupported(error))
            return std::unexpected(error);
        return Detail::renameUnlessExists(from, to);
#else
        if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
            return {};
        if (const auto error = lastErrno(); !Detail::isNoReplaceUnsupported(error))
            return std::unexpected(error);

        std::error_code statusError{};
        if (std::filesystem::is_regular_file(std::filesystem::symlink_status(from, statusError)))
        {
            const auto linked = Detail::renameByLink(from, to);
            // Once the link is there, the error is that of removing the old name.
            if (linked || !Detail::isNoReplaceUnsupported(linked.error()) ||
                areHardLinksOfOneFile(from, to).value_or(false))
                return linked;
        }
        return Detail::renameUnlessExists(from, to);
#endif
    }

#ifdef _WIN32
    bool lieOnDifferentVolumes(std::filesystem::path const& path, std::filesystem::path const& other)
    {
        // Empty when Windows cannot tell, neither path has to exist for that.
        const auto volumeOf = [](std::filesystem::path const& somewhere)
        {
            std::wstring root(somewhere.native().size() + MAX_PATH, L'\0');
            if (::GetVolumePathNameW(somewhere.c_str(), root.data(), static_cast<DWORD>(root.size())) == 0)
                return std::wstring{};
            root.resize(root.find(L'\0'));
            // The extended-length form names the same volume.
            constexpr std::wstring_view extendedShare{LR"(\\?\UNC\)"};
            constexpr std::wstring_view extended{LR"(\\?\)"};
            if (root.starts_with(extendedShare))
                root.replace(0, extendedShare.size(), LR"(\\)");
            else if (root.starts_with(extended))
                root.erase(0, extended.size());
            ::CharLowerBuffW(root.data(), static_cast<DWORD>(root.size()));
            return root;
        };
        // One volume has several roots when it is mounted in a directory or shared in the network as well.
        const auto serialOf = [](std::wstring const& root) -> std::optional<DWORD>
        {
            DWORD serial = 0;
            if (::GetVolumeInformationW(root.c_str(), nullptr, 0, &serial, nullptr, nullptr, nullptr, 0) == 0)
                return std::nullopt;
            return serial;
        };
        // A share of this computer has the serial number of the drive behind it, but Windows does not rename there.
        const auto isInNetwork = [](std::wstring const& root)
        {
            return root.starts_with(LR"(\\)") || ::GetDriveTypeW(root.c_str()) == DRIVE_REMOTE;
        };
        const auto volume = volumeOf(path);
        const auto otherVolume = volumeOf(other);
        if (volume.empty() || otherVolume.empty() || volume == otherVolume)
            return false;
        if (isInNetwork(volume) != isInNetwork(otherVolume))
            return true;
        const auto serial = serialOf(volume);
        return !serial || serial != serialOf(otherVolume);
    }
#else
    bool lieOnDifferentVolumes(std::filesystem::path const&, std::filesystem::path const&)
    {
        return false;
    }
#endif

    std::expected<void, std::error_code>
    moveIntoPlace(std::filesystem::path const& from, std::filesystem::path const& to, bool replace)
    {
        if (!replace)
            return renameNoReplace(from, to);
        std::error_code error{};
        std::filesystem::rename(from, to, error);
        if (error)
            return std::unexpected(error);
        return {};
    }
}
