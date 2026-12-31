#include <utility/permissions.hpp>

#include <fstream>
#include <string>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>

#    include <memory>
#    include <type_traits>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace Utility
{
    namespace
    {
        std::filesystem::perms readProcessUmask()
        {
#ifdef _WIN32
            return std::filesystem::perms::none;
#else
#    ifdef __linux__
            // Reading /proc leaves the mask alone, changing it would race other threads creating files.
            std::ifstream status{"/proc/self/status"};
            std::string line;
            while (std::getline(status, line))
            {
                if (line.starts_with("Umask:"))
                    return static_cast<std::filesystem::perms>(std::stoul(line.substr(6), nullptr, 8));
            }
#    endif
            const auto mask = ::umask(0);
            ::umask(mask);
            return static_cast<std::filesystem::perms>(mask);
#endif
        }

#ifndef _WIN32
        class UniqueDescriptor
        {
          public:
            explicit UniqueDescriptor(int descriptor)
                : descriptor_{descriptor}
            {}
            ~UniqueDescriptor()
            {
                if (descriptor_ >= 0)
                    ::close(descriptor_);
            }
            UniqueDescriptor(UniqueDescriptor const&) = delete;
            UniqueDescriptor& operator=(UniqueDescriptor const&) = delete;
            UniqueDescriptor(UniqueDescriptor&&) = delete;
            UniqueDescriptor& operator=(UniqueDescriptor&&) = delete;

            int get() const
            {
                return descriptor_;
            }

          private:
            int descriptor_;
        };
#endif
    }

    std::optional<std::filesystem::perms> sanitizePermissions(std::filesystem::perms permissions)
    {
        if (permissions == std::filesystem::perms::unknown)
            return std::nullopt;
        return permissions & std::filesystem::perms::all;
    }

    std::filesystem::perms processUmask()
    {
        static const auto mask = readProcessUmask();
        return mask;
    }

    std::optional<std::filesystem::perms> inheritablePermissions(std::filesystem::perms permissions)
    {
        const auto sanitized = sanitizePermissions(permissions);
        if (!sanitized)
            return std::nullopt;
        return *sanitized & ~processUmask();
    }

    std::filesystem::perms newFilePermissions()
    {
        constexpr auto readWrite = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::group_read | std::filesystem::perms::group_write |
            std::filesystem::perms::others_read | std::filesystem::perms::others_write;
        return readWrite & ~processUmask();
    }

    std::expected<void, std::error_code> restrictToOwner(std::filesystem::path const& path)
    {
#ifdef _WIN32
        static_cast<void>(path);
        return {};
#else
        const UniqueDescriptor descriptor{
            ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR)
        };
        if (descriptor.get() < 0)
            return std::unexpected(std::error_code{errno, std::generic_category()});
        if (::fchmod(descriptor.get(), S_IRUSR | S_IWUSR) != 0)
            return std::unexpected(std::error_code{errno, std::generic_category()});
        return {};
#endif
    }

    std::filesystem::perms localPermissions(std::filesystem::file_status const& status)
    {
#ifdef _WIN32
        static_cast<void>(status);
        return std::filesystem::perms::unknown;
#else
        return status.permissions();
#endif
    }

    std::expected<void, std::error_code>
    copyAttributes(std::filesystem::path const& from, std::filesystem::path const& to, bool withCreationTime)
    {
#ifdef _WIN32
        const auto lastError = []()
        {
            return std::unexpected(std::error_code{static_cast<int>(::GetLastError()), std::system_category()});
        };
        WIN32_FILE_ATTRIBUTE_DATA source{};
        if (::GetFileAttributesExW(from.c_str(), GetFileExInfoStandard, &source) == 0)
            return lastError();
        if (withCreationTime)
        {
            struct HandleCloser
            {
                void operator()(HANDLE handle) const noexcept
                {
                    if (handle != INVALID_HANDLE_VALUE)
                        ::CloseHandle(handle);
                }
            };
            const std::unique_ptr<std::remove_pointer_t<HANDLE>, HandleCloser> file{::CreateFileW(
                to.c_str(),
                FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                OPEN_EXISTING,
                0,
                nullptr
            )};
            if (file.get() == INVALID_HANDLE_VALUE ||
                ::SetFileTime(file.get(), &source.ftCreationTime, nullptr, nullptr) == 0)
                return lastError();
        }
        constexpr DWORD kept = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
        const auto attributes = ::GetFileAttributesW(to.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            return lastError();
        const auto wanted = (attributes & ~kept) | (source.dwFileAttributes & kept);
        if (wanted != attributes && ::SetFileAttributesW(to.c_str(), wanted) == 0)
            return lastError();
#else
        static_cast<void>(from);
        static_cast<void>(to);
        static_cast<void>(withCreationTime);
#endif
        return {};
    }
}
