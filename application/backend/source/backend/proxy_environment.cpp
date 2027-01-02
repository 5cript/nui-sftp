#include <backend/proxy_environment.hpp>

#include <backend/process/environment.hpp>
#include <backend/rpc_helper.hpp>
#include <proxy/environment_report.hpp>

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <utility>

Proxy::EnvironmentLookup applicationEnvironment()
{
    Environment environment{};
    environment.loadFromCurrent();
    return [variables = std::move(environment.environment())](std::string const& name) -> std::optional<std::string>
    {
        const auto found = variables.find(name);
        if (found == variables.end() || found->second.empty())
            return std::nullopt;
        return found->second;
    };
}

void registerProxyEnvironmentRpc(Nui::RpcHub& hub)
{
    hub.registerFunction(
        "Proxy::environment",
        [&hub](std::string const& responseId)
        {
            RpcHelper::callRemoteSafely(
                hub, responseId, nlohmann::json(Proxy::reportEnvironment(applicationEnvironment()))
            );
        }
    );
}
