#include <nui-file-explorer/side_id.hpp>

#include <nui/frontend/val.hpp>

namespace NuiFileExplorer
{
    SideId generateSideId()
    {
        return SideId{Nui::val::global("crypto").call<std::string>("randomUUID")};
    }
}
