#include <utility/flush_to_disk.hpp>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>

#    include <memory>
#    include <type_traits>
#else
#    include <utility/fd_guard.hpp>

#    include <fcntl.h>
#    include <unistd.h>

#    include <cerrno>
#endif

namespace Utility
{
    namespace
    {
#ifdef _WIN32
        struct HandleCloser
        {
            void operator()(HANDLE handle) const noexcept
            {
                if (handle != INVALID_HANDLE_VALUE)
                    CloseHandle(handle);
            }
        };
        using UniqueHandle = std::unique_ptr<std::remove_pointer_t<HANDLE>, HandleCloser>;

        std::error_code lastError()
        {
            return std::error_code{static_cast<int>(GetLastError()), std::system_category()};
        }
#else
        std::error_code lastErrno()
        {
            return std::error_code{errno, std::generic_category()};
        }

        std::expected<void, std::error_code> flushDescriptor(std::filesystem::path const& path, int flags)
        {
            const FdGuard descriptor{::open(path.c_str(), flags | O_CLOEXEC)};
            if (!descriptor.valid())
                return std::unexpected(lastErrno());
#    ifdef __APPLE__
            // fsync leaves the data in the drive's cache on macOS. Not every file system takes F_FULLFSYNC.
            if (::fcntl(descriptor.get(), F_FULLFSYNC) == 0)
                return {};
#    endif
            if (::fsync(descriptor.get()) != 0)
                return std::unexpected(lastErrno());
            return {};
        }
#endif
    }

    std::expected<void, std::error_code> flushToDisk(std::filesystem::path const& path)
    {
#ifdef _WIN32
        const UniqueHandle handle{CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        )};
        if (handle.get() == INVALID_HANDLE_VALUE)
            return std::unexpected(lastError());
        if (FlushFileBuffers(handle.get()) == 0)
            return std::unexpected(lastError());
        return {};
#else
        return flushDescriptor(path, O_RDONLY | O_NOFOLLOW);
#endif
    }

    std::expected<void, std::error_code> flushDirectoryToDisk(std::filesystem::path const& path)
    {
#ifdef _WIN32
        static_cast<void>(path);
        return {};
#else
        return flushDescriptor(path, O_RDONLY | O_DIRECTORY);
#endif
    }
}
