#pragma once

#include <fmt/format.h>

#include <random>
#include <string>

/**
 * @brief 16 random hexadecimal digits, for the names of temporary files that no other operation or app has.
 */
inline std::string temporaryToken()
{
    std::random_device device{};
    return fmt::format("{:08x}{:08x}", device(), device());
}
