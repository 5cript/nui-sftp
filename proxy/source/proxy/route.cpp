#include <proxy/route.hpp>

#include <fmt/format.h>

namespace Proxy
{
    namespace
    {
        std::string_view kindName(ProxyRoute const& route)
        {
            if (route.kind == ProxyKind::HttpConnect)
                return "HTTP proxy";
            if (route.remoteNameResolution)
                return "SOCKS5 proxy (names looked up by the proxy)";
            return "SOCKS5 proxy";
        }
    }

    std::string describe(ProxyRoute const& route)
    {
        const auto host = route.host.contains(':') ? fmt::format("[{}]", route.host) : route.host;
        return fmt::format("{} {}:{} from {}", kindName(route), host, route.port, route.source);
    }
}
