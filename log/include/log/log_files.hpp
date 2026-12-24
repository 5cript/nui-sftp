#pragma once

#include <compare>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace Log
{
    /**
     * @brief The version of a release of the application.
     */
    struct ReleaseVersion
    {
        unsigned int major{0};
        unsigned int minor{0};
        unsigned int patch{0};

        constexpr auto operator<=>(ReleaseVersion const&) const = default;
    };

    /**
     * @brief How many old files the rotation of a log keeps.
     */
    constexpr unsigned int rotatedLogFiles = 3u;

    /**
     * @brief The release that @p text starts with, like 1.15.0 for "1.15.0-9-gcca806303-dirty". Nothing when it starts
     *        with none.
     */
    std::optional<ReleaseVersion> parseReleaseVersion(std::string_view text);

    /**
     * @brief The release this build is, or for a build between two releases the one it is based on.
     */
    ReleaseVersion applicationVersion();

    /**
     * @brief The name of the log file that @p version writes, like "nui-sftp-1.16.0.log". Rotation puts a number
     *        before the extension: "nui-sftp-1.16.0.1.log".
     *
     * @param stem What writes the log, @ref Constants::appName or @ref Constants::workerLogName.
     */
    std::string logFileName(std::string_view stem, ReleaseVersion const& version = applicationVersion());

    /**
     * @brief The directory that the log directory setting @p directory stands for: a special path at its start and
     *        every "{appName}" are replaced, other braces are part of the path.
     */
    std::filesystem::path resolveLogDirectory(std::filesystem::path const& directory);
}
