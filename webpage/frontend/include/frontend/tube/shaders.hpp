#pragma once

#include <string>

namespace NuiSftpPage::Tube::Shaders
{
    /**
     * @brief The two sources of one program.
     */
    struct Sources
    {
        std::string vertex;
        std::string fragment;
    };

    Sources glass();
    Sources fibres();
    /**
     * @param isBurst The bytes of files on their way, instead of the ones that always stream through the tube.
     */
    Sources bytes(bool isBurst);
    Sources glow();
}
