#pragma once

#include <compare>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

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
     * @brief The first release whose log files hold no content of terminals.
     */
    constexpr ReleaseVersion firstReleaseWithCleanLogs{.major = 1, .minor = 16, .patch = 0};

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

    /**
     * @brief A log file that could not be removed, and why.
     */
    struct LogRemovalFailure
    {
        std::filesystem::path path;
        std::error_code error;
    };

    /**
     * @brief Which log files were removed and which were not.
     */
    struct LogRemovalResult
    {
        std::vector<std::filesystem::path> removed{};
        std::vector<LogRemovalFailure> failures{};
    };

    /**
     * @brief Overwrites the log files in @p directory that releases before @p version wrote with random data and
     *        removes them. Log files without a version in their name are older than every version. A missing directory
     *        is no error.
     *
     * @param stems The logs that are written to @p directory, see @ref logFileName. Only regular files with such a
     *        name are touched, "worker.log" may belong to another program in a directory the user chose.
     */
    LogRemovalResult wipeLogsBefore(
        std::filesystem::path const& directory,
        std::span<std::string_view const> stems,
        ReleaseVersion const& version
    );

    /**
     * @brief Removes the log files in @p directory that earlier releases than @p running wrote, except those of the
     *        latest of them, so what happened before an update can still be read. Rotation only counts the files of
     *        its own version and leaves all others.
     *
     *        Logs from before @ref firstReleaseWithCleanLogs are left to @ref wipeLogsBefore.
     *
     * @param stems As for @ref wipeLogsBefore, each is looked at on its own.
     */
    LogRemovalResult removeOutdatedLogs(
        std::filesystem::path const& directory,
        std::span<std::string_view const> stems,
        ReleaseVersion const& running
    );

    /**
     * @brief Wipes the log files that may hold content of terminals, removes outdated ones and logs the outcome. Does
     * nothing when
     *        @p running is itself a release that writes such logs. Never throws, the application starts without it.
     *
     * @param configuredDirectory The log directory setting, only the application itself logs there.
     * @param workerDirectory Where the worker logs, and the application too unless the setting says otherwise.
     */
    void tidyLogs(
        std::filesystem::path const& configuredDirectory,
        std::filesystem::path const& workerDirectory,
        ReleaseVersion const& running = applicationVersion()
    );
}
