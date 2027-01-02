#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <string>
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
     * @brief What a server does with the file of an upload whose data connection was reset.
     */
    enum class AbortedUpload
    {
        Kept,
        Removed,
        /** @brief Kept, mostly with a damaged end: IIS writes a cut TLS record into it without decrypting it. */
        KeptMaybeDamaged,
        /** @brief Removed or kept, whole or with a damaged end. */
        Unpredictable,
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
        /** @brief Otherwise a link looks like what it leads to, a dangling one like an empty file. */
        bool listsLinks{false};
        /** @brief Whether PWD names the directory a link led to, otherwise it names the link. */
        bool resolvesLinksInPwd{false};
        /** @brief Whether DELE of a directory is "permission denied", also of a link to one, which only RMD removes. */
        bool deniesDeleOfDirectories{false};
        /** @brief Otherwise their SIZE is denied. */
        bool tellsSizesOfUnreadableFiles{false};
        /** @brief Otherwise the server reads names in a character set of its own and stores their letters. */
        bool keepsBytesOfNames{false};
        /** @brief Whether a rename onto an existing file replaces it, otherwise it is refused. */
        bool renameReplaces{false};
        AbortedUpload abortedPlainUpload{};
        AbortedUpload abortedTlsUpload{};
        /** @brief Names of the common fixtures that its file system cannot hold. */
        std::vector<std::string> impossibleNames{};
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
     *        limits, keep where settings decide about partial uploads and replacing renames. The suites of a variant
     *        leave out the servers without it, all have default and limits.
     */
    struct ServerVariant
    {
        /** @brief Given to the entry point of the image. */
        std::vector<std::string> command{};
        std::vector<std::string> runArguments{};
        /** @brief Those of the server with the changes of this variant. */
        ServerExpectations expectations{};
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
