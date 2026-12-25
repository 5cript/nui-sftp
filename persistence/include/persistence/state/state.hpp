#pragma once

#include <log/level.hpp>
#include <persistence/state_core.hpp>

#include <persistence/state/session_options.hpp>
#include <persistence/state/session_layouts.hpp>
#include <persistence/state/termios.hpp>
#include <persistence/state/ssh_options.hpp>
#include <persistence/state/ftp_options.hpp>
#include <persistence/state/ui_options.hpp>
#include <persistence/state/queue_options.hpp>
#include <persistence/state/history_options.hpp>
#include <persistence/state/file_tracking_options.hpp>
#include <persistence/state/local_filesystem_options.hpp>
#include <persistence/state/localization_options.hpp>
#include <persistence/state/log_options.hpp>
#include <persistence/state/editor_options.hpp>

#include <array>
#include <map>
#include <string>
#include <string_view>

namespace Persistence
{
    /**
     * @brief The inheritable option groups a session is based on, by their names.
     */
    struct InheritableReferences : public DefaultMissingMember
    {
        std::string terminalOptions{"default"};
        std::string termios{"default"};
        std::string queueOptions{"default"};
        std::string historyOptions{"default"};
        std::string sshOptions{"default"};
        std::string sftpOptions{"default"};
        std::string ftpOptions{"default"};
        std::string proxyOptions{"default"};

        /** @brief Missing in the configs of versions before FTP or proxies, see DefaultMissingMember. */
        static constexpr std::array<std::string_view, 2u> silentlyDefaulted{"ftpOptions", "proxyOptions"};

        /**
         * @brief Points the inheritable options of the session at these groups.
         */
        void applyTo(SessionOptions& session) const;
    };
    BOOST_DESCRIBE_STRUCT(
        InheritableReferences,
        (),
        (terminalOptions, termios, queueOptions, historyOptions, sshOptions, sftpOptions, ftpOptions, proxyOptions)
    )

    struct State : public DefaultMissingMember
    {
        /** @brief Missing in the configs of earlier versions, see DefaultMissingMember. */
        static constexpr std::array<std::string_view, 3u> silentlyDefaulted{
            "ftpOptions",
            "editorOptions",
            "proxyOptions"
        };

        std::map<std::string, TerminalOptions> terminalOptions{};
        std::map<std::string, Termios> termios{};
        std::map<std::string, SshOptions> sshOptions{};
        std::map<std::string, SftpOptions> sftpOptions{};
        std::map<std::string, FtpOptions> ftpOptions{};
        std::map<std::string, ProxyOptions> proxyOptions{};
        std::map<std::string, SessionOptions> sessions{};
        std::map<std::string, QueueOptions> queueOptions{};
        std::map<std::string, HistoryOptions> historyOptions{};
        FileTrackingOptions fileTrackingOptions{};
        LocalFilesystemOptions localFilesystemOptions{};
        UiOptions uiOptions{};
        LogOptions logOptions{};
        LocalizationOptions localizationOptions{};
        EditorOptions editorOptions{};
        std::optional<SshSessionOptions> lastDirectConnect{};
        std::optional<InheritableReferences> lastDirectConnectInheritables{};
        /**
         * @brief The names of the one-time migrations already applied, so a value set afterwards is kept.
         */
        std::optional<std::vector<std::string>> appliedMigrations{};
        /**
         * @brief The layouts shared by the sessions of a type. Missing until gathered from the servers.
         */
        std::optional<SessionLayouts> sessionLayouts{};
        /**
         * @brief Threads of the engine all FTP sessions share, read at startup. Two when unset, at least one.
         */
        std::optional<int> ftpEngineThreads{};
        /**
         * @brief The sessions whose engine type this version does not know, or that name none, as written. Not
         * described: to_json writes them back among the sessions, except where a session of this version has the
         * same name.
         */
        std::map<std::string, nlohmann::json> unreadSessions{};

        State fullyResolve() const;

        /**
         * @brief Fills what the session leaves unset from the inheritable options it references. A reference to a
         * group that does not exist takes the default group.
         */
        void resolveReferencesOf(SessionOptions& session) const;

        /**
         * @brief Writes the first user of every SSH server into the fields earlier versions read, so switching back
         * to one keeps the servers usable.
         */
        void writeLegacyUsers();

        /**
         * @brief Moves the terminal renderer from DOM to WebGL once. Earlier Linux versions had to default to DOM.
         *
         * @return Whether the migration ran and the state has to be saved.
         */
        bool migrateTerminalRendererFromDom();

        /**
         * @brief Turns Strict Host Key Verification of the default SSH options off once, so that unknown host keys
         *        are asked about. Earlier versions wrote it turned on and never verified a host key.
         *
         * @return Whether the migration ran and the state has to be saved.
         */
        bool migrateStrictHostKeyCheckToAsking();

        /**
         * @brief Gathers the layouts earlier versions saved per server into the layouts of their type, if not done
         * yet. A name used with a different layout by another server of the type gets the server name appended.
         * The layouts of the servers stay for earlier versions.
         *
         * @return Whether the layouts were gathered and the state has to be saved.
         */
        bool gatherSessionLayouts();
    };

    BOOST_DESCRIBE_STRUCT(
        State,
        (),
        (terminalOptions,
            sessions,
            termios,
            sshOptions,
            sftpOptions,
            ftpOptions,
            proxyOptions,
            uiOptions,
            logOptions,
            localizationOptions,
            queueOptions,
            historyOptions,
            fileTrackingOptions,
            localFilesystemOptions,
            editorOptions,
            lastDirectConnect,
            lastDirectConnectInheritables,
            appliedMigrations,
            sessionLayouts,
            ftpEngineThreads)
    )

    /** @brief The most threads the FTP engine starts, whatever the config asks for. */
    inline constexpr int maximumFtpEngineThreads = 64;

    /**
     * @brief The FTP engine threads @p state asks for, two when unset, at least one and at most
     *        maximumFtpEngineThreads.
     */
    int ftpEngineThreadsOf(State const& state);

    /**
     * @brief Reads the state, setting the sessions this version cannot read aside into State::unreadSessions.
     */
    void from_json(nlohmann::json const& j, State& state);

    /**
     * @brief Writes the state, with State::unreadSessions back among the sessions.
     */
    void to_json(nlohmann::json& j, State const& state);
}