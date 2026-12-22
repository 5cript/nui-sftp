#pragma once

#include <proxy/decide.hpp>
#include <proxy/route.hpp>

#include <functional>
#include <optional>
#include <string>

namespace Proxy
{
    /**
     * @brief What a connect needs from its caller to reach a server through a proxy.
     */
    struct ProxyAccess
    {
        /** @brief The application's environment, read for the mode "From environment variables". */
        EnvironmentLookup environment{};
        /**
         * @brief The password for a route with a user and no password of its own, asked before anything connects.
         *        Nothing when the user declined.
         */
        std::function<std::optional<std::string>(ProxyRoute const&)> password{};
        /** @brief The proxy refused the password that password() gave for the route. */
        std::function<void(ProxyRoute const&)> passwordRefused{};
    };
}
