#include <proxy/environment_report.hpp>
#include <proxy/environment_url.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-optional.hpp>

namespace Proxy
{
    namespace
    {
        std::optional<SharedData::ProxyVariable> reportOf(Protocol protocol, EnvironmentLookup const& lookup)
        {
            return proxyVariable(protocol, lookup) >>= gimo::and_map(
                       [](EnvironmentVariable const& variable)
                       {
                           SharedData::ProxyVariable report{.name = variable.name};
                           if (const auto route = parseProxyUrl(variable.value, variable.name))
                               report.url = withoutPassword(variable.value);
                           else
                               report.problem = route.error().toLocalizedMessage();
                           return report;
                       }
                   );
        }
    }

    SharedData::ProxyEnvironment reportEnvironment(EnvironmentLookup const& lookup)
    {
        return SharedData::ProxyEnvironment{
            .ssh = reportOf(Protocol::Ssh, lookup),
            .ftp = reportOf(Protocol::Ftp, lookup),
            .noProxy = noProxyVariable(lookup) >>= gimo::and_map(
                [](EnvironmentVariable const& variable)
                {
                    return variable.value;
                }
            ),
        };
    }
}
