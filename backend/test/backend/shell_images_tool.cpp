#include "docker_shells.hpp"

#include <fmt/format.h>

#include <cstdio>
#include <cstdlib>

/**
 * @brief Prepares the images of the shell suites for the ctest fixture. Where the suites may skip without docker, a
 *        missing docker is no failure.
 */
int main()
{
    if (const auto available = Docker::checkAvailable(); !available)
    {
        fmt::print(stderr, "{}\n", available.error());
        return std::getenv("NUI_SFTP_SKIP_DOCKER_TESTS") != nullptr ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (const auto failure = Test::DockerShells::prepareImages())
    {
        fmt::print(stderr, "{}\n", *failure);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
