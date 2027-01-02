#pragma once

#include <nui-file-explorer/side_kind.hpp>

/**
 * @brief Which machine a side of the file explorer shows.
 */
enum class SideOrigin
{
    Local,
    Remote
};

inline NuiFileExplorer::SideKind sideKindOf(SideOrigin origin)
{
    return {.name = origin == SideOrigin::Local ? "local" : "remote"};
}
