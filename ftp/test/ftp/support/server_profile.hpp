#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace FileTransferProtocol::Test
{
    struct ServerUser
    {
        std::string name{};
        std::string password{};
    };

    /**
     * @brief What works on a server, which is not always what its FEAT says.
     */
    struct ServerFeatures
    {
        bool mlsd{false};
        bool mlst{false};
        bool mfmt{false};
        bool utf8{false};
        bool epsv{false};
    };

    enum class ModificationTimeCommand
    {
        Mfmt,
        Mdtm,
        SiteUtime,
    };

    /**
     * @brief How a server behaves where servers disagree, the mechanism behind an outcome that must not differ.
     */
    struct ServerExpectations
    {
        ServerFeatures features{};
        /** @brief What its FEAT reply lists at least. */
        std::vector<std::string> advertised{};
        ModificationTimeCommand modificationTime{};
        /** @brief Whether the text of a 550 says what went wrong. */
        bool repliesTell550Causes{false};
        /** @brief Whether a data connection that offers the TLS session of the control connection resumes it. */
        bool resumesDataSessions{false};
    };

    /**
     * @brief What starts a server.
     */
    enum class Launcher
    {
        /** @brief Every variant is a container of the image built from its Dockerfile. */
        Docker,
        /** @brief One VM has a site for every variant, vm/run.sh starts it. */
        VirtualMachine,
    };

    /**
     * @brief One configuration of a server: default, throttled for faults in mid-transfer, limits for connection
     *        limits.
     */
    struct ServerVariant
    {
        /** @brief Given to the entry point of the image. */
        std::vector<std::string> command{};
        std::vector<std::string> runArguments{};
    };

    /**
     * @brief A server of the conformance suites: everything in its directory below servers/.
     */
    struct ServerProfile
    {
        /** @brief The name of its directory. */
        std::string name{};
        std::filesystem::path directory{};
        Launcher launcher{};
        /** @brief Only of docker servers, like the arguments. */
        std::string image{};
        std::vector<std::string> runArguments{};
        std::uint16_t plainPort{0u};
        std::uint16_t explicitPort{0u};
        std::uint16_t implicitPort{0u};
        std::vector<ServerUser> users{};
        std::map<std::string, ServerVariant> variants{};
        ServerExpectations expectations{};
    };

    /**
     * @brief Reads a profile.json.
     *
     * @return The profile, or what is wrong with the file.
     */
    std::expected<ServerProfile, std::string> loadServerProfile(std::filesystem::path const& file);
}
