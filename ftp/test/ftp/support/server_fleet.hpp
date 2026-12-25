#pragma once

#include <ftp/support/server_profile.hpp>

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FileTransferProtocol::Test
{
    /**
     * @brief The servers selected by NUI_SFTP_FTP_TEST_SERVERS, from their directories below servers/. The environment
     *        variable of that name, a list with commas, goes before the list of the configure.
     *
     * @return The names of the servers, what the conformance suites run over.
     */
    std::vector<std::string> selectedServers();

    /**
     * @brief Selects the list of the configure from now on, whatever the environment says.
     */
    void useConfiguredServers();

    /**
     * @brief Those of the selected servers whose profile has @p variant.
     */
    std::vector<std::string> selectedServersWith(std::string_view variant);

    /**
     * @brief The profile of a selected server.
     */
    std::expected<ServerProfile, std::string> serverProfile(std::string_view server);

#ifndef _WIN32
    /**
     * @brief One running variant of a server.
     */
    struct ServerEndpoint
    {
        std::string server{};
        std::string variant{};
        /** @brief Empty for a site of a VM. */
        std::string container{};
        std::string address{};
    };

    /**
     * @brief Why the suites against @p server cannot run here, the reason they skip with.
     *
     * @return Nothing when they can. Asking starts the fleet when no ctest fixture did.
     */
    std::optional<std::string> serverUnavailable(std::string_view server);

    /**
     * @brief Finds a running server. Under ctest a fixture started the fleet once and left its endpoints in the file
     *        named by NUI_SFTP_FTP_FLEET_ENDPOINTS, otherwise this process starts it on first use.
     *
     * @return The endpoint, or why there is none.
     */
    std::expected<ServerEndpoint, std::string>
    serverEndpoint(std::string_view server, std::string_view variant = "default");

    /**
     * @brief Copies the fixture tree to a directory for one test alone, so tests run in parallel on one container. A
     *        VM serves the tests of one process, there it removes the directories of all earlier ones first.
     *
     * @return The absolute path of that directory on the server.
     */
    std::expected<std::string, std::string> prepareWorkspace(ServerEndpoint const& endpoint);

    /**
     * @brief Removes a directory of prepareWorkspace(). The workspaces lie on a tmpfs, which holds them until then.
     *        That of a VM stays until the next one is prepared.
     */
    std::expected<void, std::string> removeWorkspace(ServerEndpoint const& endpoint, std::string_view workspace);

    /**
     * @brief Builds the images, starts every variant of every selected server and writes the endpoints to @p file.
     *        The containers keep running until stopFleet(). Without docker the file says why the suites skip.
     *        Fails for a server in a VM, which only lives as long as the process of the tests.
     */
    std::expected<void, std::string> startFleet(std::filesystem::path const& file);

    /**
     * @brief Removes the containers named in @p file, and the file.
     */
    std::expected<void, std::string> stopFleet(std::filesystem::path const& file);
#endif
}
