#include <backend/documents/file_bytes.hpp>
#include <utility/flush_to_disk.hpp>
#include <utility/permissions.hpp>

#include <cerrno>
#include <fstream>
#include <ios>

namespace Documents
{
    namespace
    {
        std::error_code lastErrorOr(std::errc fallback)
        {
            if (errno != 0)
                return {errno, std::generic_category()};
            return std::make_error_code(fallback);
        }
    }

    std::expected<std::string, std::error_code> readBytes(std::filesystem::path const& path, std::uintmax_t size)
    {
        errno = 0;
        std::ifstream stream{path, std::ios::binary};
        if (!stream.is_open())
            return std::unexpected(lastErrorOr(std::errc::io_error));
        std::string bytes(static_cast<std::size_t>(size), '\0');
        stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (stream.bad())
            return std::unexpected(lastErrorOr(std::errc::io_error));
        bytes.resize(static_cast<std::size_t>(stream.gcount()));
        return bytes;
    }

    std::expected<void, std::error_code> writeOwnerOnly(std::filesystem::path const& path, std::string_view bytes)
    {
        if (const auto restricted = Utility::restrictToOwner(path); !restricted)
            return restricted;
        errno = 0;
        std::ofstream stream{path, std::ios::binary | std::ios::trunc};
        if (!stream.is_open())
            return std::unexpected(lastErrorOr(std::errc::io_error));
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        if (stream.fail())
            return std::unexpected(lastErrorOr(std::errc::io_error));
        return Utility::flushToDisk(path);
    }

    std::expected<void, std::error_code> createNewFile(std::filesystem::path const& path)
    {
        errno = 0;
        std::error_code ignored{};
        // An exclusive create refuses a link, a dangling one gets its target made through it.
        const auto mode = std::filesystem::is_symlink(std::filesystem::symlink_status(path, ignored))
            ? std::ios::binary | std::ios::app
            : std::ios::binary | std::ios::noreplace;
        const std::ofstream stream{path, mode};
        if (!stream.is_open())
            return std::unexpected(lastErrorOr(std::errc::file_exists));
        return {};
    }
}
