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
     * @brief The connection that starts the way to the server.
     */
    struct FirstHop
    {
        enum class Kind
        {
            /** @brief The session connects to the server itself. */
            Server,
            /** @brief The session connects to a jump host first, which connects by itself. */
            JumpHost,
            /** @brief A ProxyCommand makes the first connection, of the server or of a jump host. */
            ProxyCommand,
        };

        Kind kind{Kind::Server};
        /** @brief The host to connect to after its HostName, empty for a ProxyCommand. */
        std::string host{};
        std::uint16_t port{22u};
        std::optional<std::string> user{};
        std::string proxyCommand{};
    };

    /**
     * @brief Follows the ProxyJump chain from the server outwards as libssh does: each jump host reads the config for
     *        itself, its ProxyJump replaces the hops that remain, "ProxyJump none" clears them, and its ProxyCommand
     *        counts only when no hops remain. Jump hosts read the config with a fresh session: no options but the
     *        hop's user and port, and Includes relative to "<home>/.ssh".
     *
     * @return Why the first hop is not known: what scanConfig() reports, a chain that repeats a hop, or a chain
     *         longer than libssh can follow.
     */
    std::expected<FirstHop, std::string> findFirstHop(ConfigQuery const& query, ConfigFiles const& files);
}
