#pragma once

#include <proxy/decide.hpp>

#include <nui/rpc.hpp>

/**
 * @brief The environment of the application as it is now, for the proxy variables.
 */
Proxy::EnvironmentLookup applicationEnvironment();

/**
 * @brief Registers "Proxy::environment", which replies with the SharedData::ProxyEnvironment of the application.
 */
void registerProxyEnvironmentRpc(Nui::RpcHub& hub);
