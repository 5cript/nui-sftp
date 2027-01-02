#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace SecureShell
{
    /**
     * @brief One host of a ProxyJump value, as libssh parses it: the user up to the last '@', an IPv6 address in
     *        brackets, the port after the last ':'.
     */
    struct JumpHop
    {
        std::optional<std::string> user{};
        std::string host{};
        std::optional<std::uint16_t> port{};
    };

    /**
     * @brief The files libssh reads for a session, and what its expansions read from the system.
     */
    struct ConfigFiles
    {
        /** @brief Where "~" and "%d" lead. */
        std::filesystem::path homeDirectory{};
        /** @brief The user config, always "<home>/.ssh/config" in libssh, whatever the SSH directory is. */
        std::filesystem::path userConfig{};
        /** @brief The global config, read after the user config, nothing when there is none. */
        std::optional<std::filesystem::path> globalConfig{};
        /** @brief Where relative Includes of the global config lead. */
        std::filesystem::path globalIncludeDirectory{};
        /** @brief The name "Match localuser" and "%u" read. */
        std::string localUser{};
        /** @brief The name "%l" reads. */
        std::string localHostName{};
    };

    /**
     * @brief The files libssh reads on this system for the user running the app.
     */
    std::expected<ConfigFiles, std::string> systemConfigFiles();

    /**
     * @brief A host as a session or a jump host asks libssh for it, with the options set before the config is read.
     *        Options set here win over the config, as in libssh.
     */
    struct ConfigQuery
    {
        std::string host{};
        std::optional<std::string> user{};
        std::optional<std::uint16_t> port{};
        /** @brief The session's own ProxyJump option. */
        std::optional<std::string> proxyJump{};
        /** @brief The session's own ProxyCommand option. */
        std::optional<std::string> proxyCommand{};
        /** @brief Where relative Includes of the user config lead, "<home>/.ssh" when unset. */
        std::optional<std::filesystem::path> sshDirectory{};
        /** @brief False for a session that bypasses the config: then only its own options count. */
        bool processConfig{true};
    };

    /**
     * @brief What libssh makes of a host after reading the config.
     */
    struct ConfigEntry
    {
        /** @brief The host after HostName. */
        std::string host{};
        /** @brief Unset for the default port 22. */
        std::optional<std::uint16_t> port{};
        std::optional<std::string> user{};
        /** @brief The ProxyCommand that applies. "none" applies as nothing. */
        std::optional<std::string> proxyCommand{};
        /**
         * @brief The hops of the ProxyJump that applies, an empty list for "ProxyJump none". Unset when no ProxyJump
         *        applies, so a jump host keeps the hops that remain after it.
         */
        std::optional<std::vector<JumpHop>> proxyJump{};
    };

    /**
     * @brief Reads the config for one host as libssh does, including libssh's deviations from OpenSSH.
     *
     * @return Why the answer is not known: a value libssh rejects (every connect fails then), or something the scan
     *         cannot evaluate, such as "Match exec" or "Match localnetwork".
     */
    std::expected<ConfigEntry, std::string> scanConfig(ConfigQuery const& query, ConfigFiles const& files);

    /**
     * @brief How libssh makes the first connection of a session.
     */
    enum class SessionConnection
    {
        /** @brief libssh connects to the server itself. */
        Direct,
        ProxyJump,
        ProxyCommand,
    };

    /**
     * @brief How libssh connects a session after its options and its own config entry. On Windows a ProxyJump counts
     *        as direct, as libssh there has no jumps. With OPENSSH_PROXYJUMP=1 in the environment libssh runs a
     *        ProxyJump as a ProxyCommand.
     *
     * @return Why it is not known: what scanConfig() reports.
     */
    std::expected<SessionConnection, std::string>
    sessionConnectionOf(ConfigQuery const& query, ConfigFiles const& files);
}
