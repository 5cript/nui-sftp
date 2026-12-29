#pragma once

#include <string_view>

namespace SharedData
{
    /**
     * @brief In the name of everything that a copy or a move creates for a moment. A synchronization skips such names.
     */
    constexpr std::string_view temporaryCopyMark{".nui-sftp-copy-"};
}
