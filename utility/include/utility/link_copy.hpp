#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <system_error>

namespace Utility
{
    /**
     * @brief Creates @p destination as a copy of the link @p source itself, pointing where @p source points.
     *
     * On Windows a junction becomes a junction to the same target, which unlike a symlink needs no privilege. Every
     * other link is copied by std::filesystem::copy_symlink. @p destination must not exist.
     */
    std::expected<void, std::error_code> copyLink(std::filesystem::path const& source, std::filesystem::path const& destination);

    /**
     * @brief Why a file was not replaced by a link.
     */
    struct ReplaceByLinkError
    {
        std::error_code error{};
        /** @brief The file has this name now, it could not be moved back. */
        std::optional<std::filesystem::path> keptAs{};
    };

    /**
     * @brief Puts a copy of the link @p source in the place of the file or link @p destination, which stays when the
     *        link cannot be created.
     * @param temporary A free name next to @p destination, which the link has first. For Windows, where a link to a
     *        directory cannot replace a file, @p destination has it with ".old" meanwhile.
     */
    std::expected<void, ReplaceByLinkError> replaceByLink(
        std::filesystem::path const& source,
        std::filesystem::path const& temporary,
        std::filesystem::path const& destination
    );

    namespace Detail
    {
        /**
         * @brief Gives the link @p link the name of @p destination, which is moved to @p aside first and deleted once
         *        the link is there.
         */
        std::expected<void, ReplaceByLinkError> exchangeForLink(
            std::filesystem::path const& link,
            std::filesystem::path const& destination,
            std::filesystem::path const& aside
        );
    }
}
