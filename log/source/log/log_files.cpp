#include <log/log_files.hpp>
#include <constants/persistence.hpp>
#include <nui/backend/filesystem/special_paths.hpp>
#include <paths/native.hpp>
#include <version.hpp>

#include <boost/algorithm/string/replace.hpp>
#include <fmt/format.h>

#include <array>
#include <charconv>
#include <cstddef>
#include <optional>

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
}
