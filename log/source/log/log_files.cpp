#include <log/log_files.hpp>
#include <log/log.hpp>
#include <constants/persistence.hpp>
#include <nui/backend/filesystem/special_paths.hpp>
#include <paths/native.hpp>
#include <utility/error_message.hpp>
#include <utility/flush_to_disk.hpp>
#include <utility/link_safe_remove.hpp>
#include <version.hpp>

#include <boost/algorithm/string/replace.hpp>
#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <ranges>
#include <span>

namespace Log
{
    namespace fs = std::filesystem;

    namespace
    {
        /**
         * @brief Takes the version at the start of @p text off it, what follows the patch number stays.
         */
        constexpr std::optional<ReleaseVersion> takeVersion(std::string_view& text)
        {
            std::array<unsigned int, 3> numbers{};
            auto rest = text;
            for (std::size_t index = 0; index != numbers.size(); ++index)
            {
                if (index != 0)
                {
                    if (!rest.starts_with('.'))
                        return std::nullopt;
                    rest.remove_prefix(1);
                }
                const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), numbers[index]);
                if (parsed.ec != std::errc{})
                    return std::nullopt;
                rest.remove_prefix(static_cast<std::size_t>(parsed.ptr - rest.data()));
            }
            text = rest;
            return ReleaseVersion{.major = numbers[0], .minor = numbers[1], .patch = numbers[2]};
        }

        constexpr std::optional<ReleaseVersion> versionOfBuild()
        {
            std::string_view text{VERSION};
            return takeVersion(text);
        }
        static_assert(versionOfBuild().has_value(), "The version of the application has to start with a release.");

        /**
         * @brief What the name of a log file tells.
         */
        struct LogName
        {
            std::string_view stem;
            /** @brief None for a log of a release that did not name its version. */
            std::optional<ReleaseVersion> version;
        };

        struct LogFile
        {
            fs::path path;
            LogName name;
        };

        bool isRotationNumber(std::string_view text)
        {
            return std::ranges::any_of(
                std::views::iota(1u, rotatedLogFiles + 1u),
                [text](unsigned int number)
                {
                    return text == std::to_string(number);
                }
            );
        }

        /**
         * @brief Reads the name of a log file, current or rotated. None when it is not one of @p stems.
         */
        std::optional<LogName> parseLogName(std::string_view name, std::span<std::string_view const> stems)
        {
            constexpr std::string_view extension{".log"};
            const auto stem = std::ranges::find_if(
                stems,
                [name](std::string_view candidate)
                {
                    return name.starts_with(candidate);
                }
            );
            if (stem == stems.end() || !name.ends_with(extension))
                return std::nullopt;
            name.remove_suffix(extension.size());
            name.remove_prefix(stem->size());

            LogName result{.stem = *stem, .version = std::nullopt};
            if (name.starts_with('-'))
            {
                name.remove_prefix(1);
                result.version = takeVersion(name);
                if (!result.version)
                    return std::nullopt;
            }
            if (!name.empty() && !(name.starts_with('.') && isRotationNumber(name.substr(1))))
                return std::nullopt;
            return result;
        }

        std::vector<LogFile> findLogs(fs::path const& directory, std::span<std::string_view const> stems)
        {
            std::vector<LogFile> found{};
            std::error_code error{};
            for (
                fs::directory_iterator entry{directory, error}; !error && entry != fs::directory_iterator{};
                entry.increment(error)
            )
            {
                std::error_code statusError{};
                // Not a link: overwriting would follow it.
                if (entry->symlink_status(statusError).type() != fs::file_type::regular)
                    continue;
                if (const auto name = parseLogName(Paths::nativeToUtf8(entry->path().filename()), stems))
                    found.push_back({.path = entry->path(), .name = *name});
            }
            return found;
        }

        std::mt19937_64 seededGenerator()
        {
            std::random_device device{};
            std::array<std::random_device::result_type, 8> seed{};
            std::ranges::generate(seed, std::ref(device));
            std::seed_seq sequence(seed.begin(), seed.end());
            return std::mt19937_64{sequence};
        }

        /**
         * @brief Replaces the content of @p file with random data, on the disk and not only in the system's cache.
         */
        std::expected<void, std::error_code> overwriteWithRandomData(fs::path const& file, std::mt19937_64& generator)
        {
            std::error_code error{};
            auto remaining = fs::file_size(file, error);
            if (error)
                return std::unexpected(error);

            // Opened for reading too, or the file would be truncated and the data would go to other blocks.
            std::fstream stream{file, std::ios::in | std::ios::out | std::ios::binary};
            std::array<std::uint64_t, 8192> block{};
            const auto bytes = std::as_bytes(std::span{block});
            while (stream && remaining != 0)
            {
                std::ranges::generate(block, std::ref(generator));
                const auto count = std::min<std::uintmax_t>(remaining, bytes.size());
                stream.write(reinterpret_cast<char const*>(bytes.data()), static_cast<std::streamsize>(count));
                remaining -= count;
            }
            stream.close();
            if (!stream)
                return std::unexpected(std::make_error_code(std::errc::io_error));

            return Utility::flushToDisk(file);
        }

        std::expected<void, std::error_code> wipe(fs::path const& file, std::mt19937_64& generator)
        {
            return overwriteWithRandomData(file, generator) >>= gimo::and_then(
                       [&file]() -> std::expected<void, std::error_code>
                       {
                           std::error_code error{};
                           Utility::removeNoFollow(file, error);
                           if (error)
                               return std::unexpected(error);
                           return {};
                       }
                   );
        }

        void
        tidyDirectory(fs::path const& directory, std::span<std::string_view const> stems, ReleaseVersion const& running)
        {
            const auto wiped = wipeLogsBefore(directory, stems, firstReleaseWithCleanLogs);
            for (auto const& file : wiped.removed)
                Log::info("Wiped the log file of an earlier version: '{}'", Paths::nativeToUtf8(file));
            for (auto const& [file, error] : wiped.failures)
            {
                Log::warn(
                    Log::Toast::Skip,
                    "Could not wipe the log file of an earlier version, the next start tries again: '{}': {}",
                    Paths::nativeToUtf8(file),
                    Utility::errorMessage(error)
                );
            }

            const auto outdated = removeOutdatedLogs(directory, stems, running);
            for (auto const& file : outdated.removed)
                Log::info("Removed the outdated log file: '{}'", Paths::nativeToUtf8(file));
            for (auto const& [file, error] : outdated.failures)
            {
                Log::warn(
                    Log::Toast::Skip,
                    "Could not remove the outdated log file: '{}': {}",
                    Paths::nativeToUtf8(file),
                    Utility::errorMessage(error)
                );
            }
        }
    }

    std::optional<ReleaseVersion> parseReleaseVersion(std::string_view text)
    {
        return takeVersion(text);
    }

    ReleaseVersion applicationVersion()
    {
        return *versionOfBuild();
    }

    std::string logFileName(std::string_view stem, ReleaseVersion const& version)
    {
        return fmt::format("{}-{}.{}.{}.log", stem, version.major, version.minor, version.patch);
    }

    fs::path resolveLogDirectory(fs::path const& directory)
    {
        return Paths::nativeFromUtf8(
            boost::algorithm::replace_all_copy(
                Paths::nativeToUtf8(Nui::resolvePath(directory)), "{appName}", Constants::appName
            )
        );
    }

    LogRemovalResult
    wipeLogsBefore(fs::path const& directory, std::span<std::string_view const> stems, ReleaseVersion const& version)
    {
        LogRemovalResult result{};
        std::optional<std::mt19937_64> generator{};
        for (auto const& [path, name] : findLogs(directory, stems))
        {
            if (name.version && *name.version >= version)
                continue;
            if (!generator)
                generator = seededGenerator();
            if (const auto wiped = wipe(path, *generator); wiped)
                result.removed.push_back(path);
            else
                result.failures.push_back({.path = path, .error = wiped.error()});
        }
        return result;
    }

    LogRemovalResult removeOutdatedLogs(
        fs::path const& directory,
        std::span<std::string_view const> stems,
        ReleaseVersion const& running
    )
    {
        LogRemovalResult result{};
        const auto logs = findLogs(directory, stems);
        for (auto const stem : stems)
        {
            std::map<ReleaseVersion, std::vector<fs::path>> earlier{};
            for (auto const& [path, name] : logs)
            {
                if (name.stem == stem && name.version >= firstReleaseWithCleanLogs && name.version < running)
                    earlier[*name.version].push_back(path);
            }
            if (!earlier.empty())
                earlier.erase(std::prev(earlier.end()));

            for (auto const& path : earlier | std::views::values | std::views::join)
            {
                std::error_code error{};
                Utility::removeNoFollow(path, error);
                if (error)
                    result.failures.push_back({.path = path, .error = error});
                else
                    result.removed.push_back(path);
            }
        }
        return result;
    }

    void tidyLogs(fs::path const& configuredDirectory, fs::path const& workerDirectory, ReleaseVersion const& running)
    {
        if (running < firstReleaseWithCleanLogs)
            return;

        constexpr std::array stems{Constants::appName, Constants::workerLogName};
        try
        {
            const auto configured = resolveLogDirectory(configuredDirectory).lexically_normal();
            const auto worker = resolveLogDirectory(workerDirectory).lexically_normal();
            tidyDirectory(worker, stems, running);
            if (configured != worker)
                tidyDirectory(configured, std::span{stems}.first(1), running);
        }
        catch (std::exception const& exception)
        {
            Log::error(
                Log::Toast::Skip, "Could not tidy the log files, going on: {}", Utility::errorMessage(exception)
            );
        }
    }
}
