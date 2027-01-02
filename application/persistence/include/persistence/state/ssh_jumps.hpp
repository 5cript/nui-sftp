#pragma once

#include <paths/local_path_segment.hpp>
#include <utility/algorithm/case_convert.hpp>

#include <optional>
#include <string>

namespace Persistence
{
    /**
     * @brief Whether libssh has ProxyJump and ProxyCommand on @p platform. On Windows it ignores a ProxyJump and
     *        fails to connect with a ProxyCommand.
     */
    constexpr bool hasSshJumps(Paths::LocalPlatform platform)
    {
        return platform != Paths::LocalPlatform::Windows;
    }

    /**
     * @brief Whether @p option, a ProxyJump or ProxyCommand, applies. "none" turns it off.
     */
    inline bool isJumpSet(std::optional<std::string> const& option)
    {
        return option && !option->empty() && Utility::Algorithm::caseInsensitiveCompare(*option, "none") != 0;
    }
}
