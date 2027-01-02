#pragma once

#include <proxy/decide.hpp>

#include <shared_data/proxy_environment.hpp>

namespace Proxy
{
    /**
     * @brief The proxies decide() takes from the environment, for the settings. Holds no password.
     */
    SharedData::ProxyEnvironment reportEnvironment(EnvironmentLookup const& lookup);
}
