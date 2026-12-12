#pragma once

#include <shared_data/documents/document_failures.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <system_error>

namespace Documents
{
    /**
     * @brief What a document needs to know about a local file, links followed.
     */
    struct LocalFileFacts
    {
        bool regularFile{false};
        std::uintmax_t size{0u};
        std::filesystem::file_time_type modified{};
        std::filesystem::perms permissions{std::filesystem::perms::none};
        /** @brief The file belongs to another user than the process. Never set on Windows, which has no owner check. */
        bool ownedByAnotherUser{false};
    };

    using LocalFileStat = std::function<std::expected<LocalFileFacts, std::error_code>(std::filesystem::path const&)>;

    /**
     * @brief The facts of the file at @p path. A path that does not exist fails with
     *        std::errc::no_such_file_or_directory.
     */
    std::expected<LocalFileFacts, std::error_code> statLocalFile(std::filesystem::path const& path);

    /**
     * @brief Why a document of a file with @p facts is read-only, nothing when it is editable.
     */
    std::optional<SharedData::DocumentReadOnlyReason> readOnlyReasonOf(LocalFileFacts const& facts);
}
