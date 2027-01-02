#pragma once

#include <shared_data/shared_data.hpp>

#include <optional>
#include <string>

namespace SharedData
{
    /**
     * @brief The environment variable the sessions of a protocol take their proxy from, for the settings.
     */
    struct ProxyVariable
    {
        std::string name{};
        /** @brief The value with "***" for its password. Empty with a problem. */
        std::string url{};
        /** @brief Why no session can use the value, without its credentials. Built with Utility::localizedMessage. */
        std::optional<std::string> problem{std::nullopt};
    };
    BOOST_DESCRIBE_STRUCT(ProxyVariable, (), (name, url, problem))

    /**
     * @brief The proxies the environment of the application names, nothing for a protocol without one.
     */
    struct ProxyEnvironment
    {
        std::optional<ProxyVariable> ssh{std::nullopt};
        std::optional<ProxyVariable> ftp{std::nullopt};
        /** @brief The value of no_proxy or NO_PROXY: the hosts connected to directly. */
        std::optional<std::string> noProxy{std::nullopt};
    };
    BOOST_DESCRIBE_STRUCT(ProxyEnvironment, (), (ssh, ftp, noProxy))
}
