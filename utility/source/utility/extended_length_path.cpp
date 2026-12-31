#include <utility/extended_length_path.hpp>

#include <string>

namespace Utility
{
#ifdef _WIN32
    std::filesystem::path extendedLengthPath(std::filesystem::path const& path)
    {
        if (isExtendedLengthPath(path))
            return path;
        const std::wstring native = path.lexically_normal().make_preferred().native();
        if (native.starts_with(LR"(\\)"))
            return std::filesystem::path{LR"(\\?\UNC\)" + native.substr(2)};
        if (native.size() >= 3 && native[1] == L':' && native[2] == L'\\')
            return std::filesystem::path{LR"(\\?\)" + native};
        return path;
    }

    bool isExtendedLengthPath(std::filesystem::path const& path)
    {
        auto const& native = path.native();
        return native.starts_with(LR"(\\?\)") || native.starts_with(LR"(\\.\)");
    }

    std::filesystem::path withoutExtendedLengthPrefix(std::filesystem::path const& path)
    {
        auto const& native = path.native();
        if (native.starts_with(LR"(\\?\UNC\)"))
            return std::filesystem::path{LR"(\\)" + native.substr(8)};
        if (native.starts_with(LR"(\\?\)"))
            return std::filesystem::path{native.substr(4)};
        return path;
    }

    std::filesystem::path directoryOf(std::filesystem::path const& path)
    {
        // \\?\C:
        constexpr std::size_t driveLength = 6;
        const auto directory = path.parent_path();
        auto const& native = directory.native();
        if (isExtendedLengthPath(directory) && native.size() == driveLength && native.back() == L':')
            return std::filesystem::path{native + L'\\'};
        return directory;
    }
#else
    std::filesystem::path extendedLengthPath(std::filesystem::path const& path)
    {
        return path;
    }

    bool isExtendedLengthPath(std::filesystem::path const&)
    {
        return false;
    }

    std::filesystem::path withoutExtendedLengthPrefix(std::filesystem::path const& path)
    {
        return path;
    }

    std::filesystem::path directoryOf(std::filesystem::path const& path)
    {
        return path.parent_path();
    }
#endif
}
