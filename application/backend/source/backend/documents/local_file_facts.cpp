#include <backend/documents/local_file_facts.hpp>

#ifndef _WIN32
#    include <sys/stat.h>
#    include <unistd.h>
#endif

#include <cerrno>

namespace Documents
{
    std::expected<LocalFileFacts, std::error_code> statLocalFile(std::filesystem::path const& path)
    {
        std::error_code error{};
        const auto status = std::filesystem::status(path, error);
        if (status.type() == std::filesystem::file_type::not_found)
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        if (error)
            return std::unexpected(error);

        LocalFileFacts facts{
            .regularFile = std::filesystem::is_regular_file(status),
            .permissions = status.permissions(),
        };
        if (!facts.regularFile)
            return facts;

        facts.size = std::filesystem::file_size(path, error);
        if (error)
            return std::unexpected(error);
        facts.modified = std::filesystem::last_write_time(path, error);
        if (error)
            return std::unexpected(error);

#ifndef _WIN32
        struct ::stat attributes{};
        if (::stat(path.c_str(), &attributes) != 0)
            return std::unexpected(std::error_code{errno, std::generic_category()});
        facts.ownedByAnotherUser = attributes.st_uid != ::geteuid();
#endif
        return facts;
    }

    std::optional<SharedData::DocumentReadOnlyReason> readOnlyReasonOf(LocalFileFacts const& facts)
    {
        if (facts.ownedByAnotherUser)
            return SharedData::DocumentReadOnlyReason::OwnedByAnotherUser;
        if ((facts.permissions & std::filesystem::perms::owner_write) == std::filesystem::perms::none)
            return SharedData::DocumentReadOnlyReason::WriteProtected;
        return std::nullopt;
    }
}
