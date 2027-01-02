#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Proxy
{
    /**
     * @brief The entries of a NO_PROXY value: split at commas, blanks around them removed, empty ones dropped.
     */
    std::vector<std::string> bypassEntriesOf(std::string_view noProxy);

    /**
     * @brief Whether @p host is connected to directly, by NO_PROXY rules: "*" alone matches everything, a name matches
     *        itself and its subdomains (with or without a leading dot), an IPv4 or IPv6 address matches the same
     *        address, a CIDR range the addresses in it. Case and a trailing dot do not matter. The host is not looked
     *        up: a name never matches an address entry.
     */
    bool bypasses(std::vector<std::string> const& entries, std::string_view host);
}
