#pragma once

#include <backend/session.hpp>
#include <backend/documents/document_backups.hpp>
#include <backend/documents/document_store.hpp>
#include <backend/documents/remote_documents.hpp>
#include <backend/file_tracking/local_watch_manager.hpp>
#include <backend/ftp/certificate_trust.hpp>
#include <backend/ftp/certificate_trust_store.hpp>
#include <backend/ftp/ftp_engine_context.hpp>
#include <backend/file_tracking/temp_dir_instance_manager.hpp>
#include <backend/local_operation_queue.hpp>
#include <backend/connection_cuts.hpp>
#include <backend/password/password_provider.hpp>
#include <backend/password/password_request.hpp>
#include <backend/sftp/bulk_resume_registry.hpp>
#include <backend/sftp/kept_transfer_registry.hpp>
#include <backend/ssh/host_key_provider.hpp>
#include <log/toast.hpp>
#include <persistence/state/editor_options.hpp>
#include <persistence/state/file_tracking_options.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state_holder.hpp>
#include <proxy/proxy_access.hpp>
#include <shared_data/file_tracking/watch_options.hpp>
#include <backend/rpc_helper.hpp>

#include <nui/rpc.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/strand.hpp>

#include <atomic>
#include <expected>
#include <filesystem>
#include <memory>
#include <map>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <tuple>
#include <thread>
#include <utility>

/**
 * @brief The engine a SessionManager::connect call asks for: SSH without "engineType", else the one it names, SSH or
 *        FTP.
 *
 * @return Why it names none of them.
 */
std::expected<Persistence::TerminalEngineType, std::string> connectedEngineOf(nlohmann::json const& parameters);

class SessionManager
    : public std::enable_shared_from_this<SessionManager>
    , public RpcHelper::StrandRpc
{
  public:
    /**
     * @param ftpEngine Runs the FTP sessions, outlives the shutdown() of this manager.
     */
    SessionManager(
        boost::asio::any_io_executor executor,
        Persistence::StateHolder& stateHolder,
        Nui::Window& wnd,
        Nui::RpcHub& hub,
        FtpEngineContext& ftpEngine
    );
    ~SessionManager();
    SessionManager(SessionManager const&) = delete;
    SessionManager& operator=(SessionManager const&) = delete;
    SessionManager(SessionManager&&) = delete;
    SessionManager& operator=(SessionManager&&) = delete;

    void registerRpc();

    /**
     * @brief Whether the sessions refuse local deletes, as the local filesystem options say. Refused until set.
     */
    void preventLocalDeletion(bool prevent);

    /**
     * @brief Starts file tracking on the strand of the sessions: the instances of temporary downloads below
     *        @p temporaryDownloadsDirectory and the watches of local items. Call once, before the first session.
     */
    void startFileTracking(std::filesystem::path const& temporaryDownloadsDirectory);

    /**
     * @brief The options a new watch starts with from now on. Safe to call from any thread.
     */
    void fileTrackingDefaults(Persistence::FileTrackingOptions const& options);

    /**
     * @brief Refuses larger files from the next local or remote open of a document on. Safe to call from any
     *        thread.
     */
    void editorOptions(Persistence::EditorOptions const& options);

    void addPasswordProvider(int priority, PasswordProvider* provider);

    /**
     * @brief Who is asked whether to trust a certificate of an FTP server that was refused. Without one such a
     *        certificate fails the connect.
     */
    void setTrustProvider(FtpConnect::TrustProvider* provider);

    /**
     * @brief Where the keys the user trusts for FTP servers are kept. Until one is set they are kept for this run
     *        only.
     */
    void setTrustStore(std::shared_ptr<FtpConnect::CertificateTrustStore> store);

    /**
     * @brief Who is asked whether to trust a host key of an SSH server that no known hosts file holds. Without one
     *        such a key fails the connect.
     */
    void setHostKeyProvider(HostKeyProvider* provider);
    void joinSessionAdder();
    /**
     * @brief Makes the connection of a new session on the strand, handed the callback for its loss.
     */
    using Connect =
        std::function<std::expected<SessionConnection, std::string>(std::function<void()> onConnectionLoss)>;

    /**
     * @brief Connects a new session through @p connect, @p onComplete hears its id or why it failed and reports it.
     *        Refused once shutdown() closed the sessions.
     * @param sftpOptions The transfer options of the session.
     */
    void addSession(
        Connect connect,
        Persistence::SftpOptions sftpOptions,
        std::function<void(std::optional<Ids::SessionId> const&, std::optional<std::string> const& errorMessage)>
            onComplete
    );

    /**
     * @brief Connects to the FTP server of @p sessionOptions, whose references are resolved. Trusts the key the trust
     *        store holds for the server, asks the trust provider about a certificate that was refused, and the
     *        password providers for the password unless the login is anonymous.
     */
    Connect ftpConnect(Persistence::FtpSessionOptions sessionOptions);

    /**
     * @brief Connects to the SSH server of @p sessionOptions, asking for passwords and key phrases through the
     *        password providers. A host key that no known hosts file holds is put to the host key provider first,
     *        unless the options verify strictly. A key trusted there is not asked about again in this run of the
     *        application. A changed host key is put to the provider every time and refused.
     */
    Connect secureShellConnect(Persistence::SshSessionOptions sessionOptions);

    /**
     * @brief Asks the host key provider about a host key, on the strand, which it blocks until the answer. An unknown
     *        key trusted for its server in this run is trusted without asking. Another unknown key for that server is
     *        shown as a changed one and refused. A prompt that shutdown() cancels or that no provider can answer is
     *        refused.
     */
    SecureShell::HostKeySource hostKeySource();

    /**
     * @brief The environment of the application and the proxy passwords, for a connect on the strand. A proxy password
     *        is asked once per proxy host, port and user in a run of the application, a refused one again.
     */
    ::Proxy::ProxyAccess proxyAccess();

    /**
     * @brief The password of the user of @p route: the one given before in this run, else asked of the password
     *        providers. On the strand, which it blocks until the answer.
     */
    std::optional<std::string> proxyPasswordFor(::Proxy::ProxyRoute const& route);

    /**
     * @brief Asks the trust provider about a certificate, on the strand, which it blocks until the answer. A prompt
     *        that shutdown() cancels or that no provider can answer is refused, like a declined password prompt.
     */
    FtpConnect::TrustSource trustSource();

    /**
     * @brief @p connect, which also sets @p passwordDeclined to whether the last password or trust prompt during it
     *        got no answer: a prompt the user cancelled, that no provider answered or that shutdown() cancelled. A
     *        prompt answered after a declined one makes what follows a failure of its own.
     */
    Connect noticingDeclinedPasswords(Connect connect, std::shared_ptr<bool> passwordDeclined);

    /**
     * @brief What a SessionManager::connect call connects with.
     */
    struct ConnectRequest
    {
        Persistence::TerminalEngineType engine{Persistence::TerminalEngineType::ssh};
        Connect connect{};
        /** @brief The transfer options of the session. */
        Persistence::SftpOptions sftpOptions{};
    };

    /**
     * @brief The connect that the parameters of a SessionManager::connect call ask for, see
     *        registerRpcSessionConnect(). Its connect sets @p passwordDeclined, see noticingDeclinedPasswords().
     *
     * @return Why the parameters name no engine to connect with or no options it can read.
     */
    std::expected<ConnectRequest, std::string>
    connectRequestOf(nlohmann::json const& parameters, std::shared_ptr<bool> passwordDeclined);

    /**
     * @brief Cancels pending and later password prompts, stops a running FTP login, closes every session and refuses
     *        new ones, and waits until the strand has run its queued work. The FTP engine may go afterwards.
     *
     * Call before the window shuts down, never from within the strand.
     */
    void shutdown();

    friend int
    askPassDefault(char const* prompt, char* buf, std::size_t length, int echo, int verify, void* userdata) noexcept;

    // void startUpdateDispatching();
    // void stopUpdateDispatching();

  private:
    // void dispatchUpdates();

    /**
     * @brief Asks the password providers in the order of their priority until one answers. On the strand, which it
     *        blocks until then.
     *
     * @param whatFor What the prompt asks for, "password" or "keyPhrase".
     * @return The password, nothing when every provider declined, prompts are cancelled or asking failed.
     */
    std::optional<std::string> askPassword(std::string const& whatFor, std::string const& prompt) noexcept;

    /**
     * @brief Asks the providers as askPassword() does, and lets what they throw through.
     */
    std::optional<std::string> askProviders(std::string const& whatFor, std::string const& prompt);

    /**
     * @brief Asks the trust provider whether to trust the certificate of @p question. On the strand, which it blocks
     *        until then.
     *
     * @return What the user decided, Refused also when prompts are cancelled or asking failed.
     */
    FtpConnect::TrustAnswer askTrust(FtpConnect::TrustQuestion const& question) noexcept;

    /**
     * @brief Asks as askTrust() does, and lets what the provider throws through.
     */
    FtpConnect::TrustAnswer askTrustProvider(FtpConnect::TrustQuestion const& question);

    /**
     * @brief Asks the host key provider whether to trust the host key of @p question, unless it is an unknown one
     *        that was trusted for its server in this run. On the strand, which it blocks until then.
     *
     * @return What the user decided, Refused also when prompts are cancelled or asking failed.
     */
    SecureShell::HostKeyAnswer askAboutHostKey(SecureShell::HostKeyQuestion const& question) noexcept;

    /**
     * @brief Asks as askAboutHostKey() does, and lets what the provider throws through.
     *
     * @return Nothing when a provider had to be asked and there is none.
     */
    std::optional<SecureShell::HostKeyAnswer> askHostKeyProvider(SecureShell::HostKeyQuestion const& question);

    /**
     * @brief Waits on the strand for the answer @p ask is handed the callback of, as the pending request, so that
     *        shutdown() can cancel the wait.
     *
     * @param refused The answer of a prompt that is cancelled or never begins.
     */
    template <typename Answer>
    Answer awaitPromptAnswer(Answer refused, std::function<void(std::function<void(Answer)>)> const& ask);

    /**
     * @brief Stops and removes every session, later ones are refused. On the strand.
     */
    void closeAllSessions();

    /**
     * Handles calls from the frontend to connect to a new server with the following payload:
     * {
     *     engineType: "ssh" or "ftp" (optional, default "ssh"),
     *     engineOptions: Persistence::SshSessionOptions or Persistence::FtpSessionOptions,
     *     showFailureToast: bool (optional, default true)
     * }
     * and answers {id} or {error, cancelled}, cancelled when a password prompt got no password, so retrying on its own
     * would only ask again.
     */
    void registerRpcSessionConnect();

    /**
     * Handles calls from the frontend to disconnect from an ssh server with the following payload:
     * {
     *     sessionId: string
     * }
     */
    void registerRpcSessionDisconnect();

    /**
     * @brief Removes a session and closes all its channels, then answers @p reply. From any thread: the session's
     *        connection is cut off at once, what waits on the strand for its server ends.
     */
    void removeSession(Ids::SessionId sessionId, RpcHelper::RpcOnce reply);

    /**
     * @brief Stops the session and removes it. On the strand.
     * @param connectionLost The session lost its connection, its watches tell the frontend why they end.
     * @return False when there is no such session.
     */
    bool eraseSession(Ids::SessionId const& sessionId, bool connectionLost);

    /**
     * @brief Removes a session that lost its connection and tells the frontend, unless it was removed before. On the
     *        strand.
     */
    void onSessionLost(Ids::SessionId const& sessionId);

    /**
     * @brief Handles "Session::sftp::adoptBulkResume" — pulls saved bulk
     *        operations from @c bulkResumeRegistry_ and re-enqueues them
     *        into the named session's OperationQueue.  Called from
     *        Session::applySnapshot during a seamless reconnect.
     */
    void registerRpcAdoptBulkResume();

    /**
     * @brief Handles "Session::sftp::discardBulkResume" — removes saved
     *        bulk-operation backups by id without consuming them.  Called
     *        from the dying frontend Session's destructor when the user
     *        abandons the reconnect.
     */
    void registerRpcDiscardBulkResume();

    /**
     * @brief Handles "SessionManager::forgetKeptTransfers" with {operationIds}: takes the transfers that kept their
     *        partial files out of the registry, the files stay. For a card that goes while no session is connected,
     *        a connected one asks its queue, see OperationQueue::forgetKept.
     */
    void registerRpcForgetKeptTransfers();

    /**
     * @brief Handles "SessionManager::discardKeptTransfers" with {operationIds}: deletes the partial files of the
     *        kept transfers that have none on a server, for a card that is discarded while no session is connected.
     *        Replies with {discarded}, the ids nothing is kept under anymore. The others stay for a session.
     */
    void registerRpcDiscardKeptTransfers();

    /**
     * @brief Handles "SessionManager::operationsAtClose": replies with SharedData::OperationsAtClose, how many
     *        operations each session's queue holds but the document saves, sessions without any left out, and how
     *        many the local operation queue holds. For the question of the app's close.
     */
    void registerRpcOperationsAtClose();

    /**
     * @brief Handles "SessionManager::abortOperationsAtClose" (partial files on cancel): cancels the operations of
     *        every queue but the document saves and replies once each session's queue reported its cancels done, at
     *        most after CancelsAtClose::limit, which runs off the strand.
     */
    void registerRpcAbortOperationsAtClose();

    /**
     * @brief Handles "FileTracking::countOrphaned" with {count} and "FileTracking::forceCleanup" with {removed}: the
     *        instance directories no live process holds, which the latter removes.
     */
    void registerRpcOrphanedInstances();

    /**
     * @brief Handles "FileTracker::stopAll": a frontend that loads ends the watches of the one before it (a reload),
     *        nobody is left to see them.
     */
    void registerRpcStopFileTracking();

    /**
     * @brief Makes a new request the pending one, so that shutdown() can cancel it. Password and trust prompts share
     *        it, one at a time on the strand.
     *
     * @return The request, or nullptr once prompts are cancelled.
     */
    std::shared_ptr<PasswordRequest> beginPasswordRequest();

    /**
     * @brief Clears the pending request set by beginPasswordRequest().
     */
    void endPasswordRequest() noexcept;

  private:
    std::atomic_bool updateDispatchRunning_{false};
    Persistence::StateHolder* stateHolder_{};
    /** @brief Outlives every session, see shutdown(). */
    FtpEngineContext* ftpEngine_{};
    /** @brief Set by shutdown() once the sessions are closed, new ones are refused from then on. On the strand. */
    bool sessionsClosed_{false};
    /** @brief Outlive the sessions, which watch through them. */
    std::unique_ptr<FileTracking::TempDirInstanceManager> temporaryInstances_{};
    std::unique_ptr<FileTracking::LocalWatchManager> localWatches_{};
    /** @brief Read and written on the strand. */
    SharedData::WatchOptions fileTrackingDefaults_{};
    std::unordered_map<Ids::SessionId, std::shared_ptr<Session>, Ids::IdHash> sessions_{};
    /** @brief Read by the local operation queue on each local delete the explorer asks for. */
    std::shared_ptr<std::atomic_bool> localDeletionPrevented_{std::make_shared<std::atomic_bool>(true)};
    /** @brief Shared with every session, outlives them all, so a local delete never ends with its session. */
    std::shared_ptr<LocalOperationQueue> localOperationQueue_;
    /** @brief The connections of the sessions, which shutdown() cuts off before it waits for the strand. */
    std::shared_ptr<ConnectionCuts> connectionCuts_{std::make_shared<ConnectionCuts>()};

    std::map<int, PasswordProvider*> passwordProviders_{};
    /** @brief On the strand. */
    FtpConnect::TrustProvider* trustProvider_{nullptr};
    /** @brief On the strand, the store itself is thread-safe. */
    std::shared_ptr<FtpConnect::CertificateTrustStore> trustStore_{
        std::make_shared<FtpConnect::CertificateTrustStore>()
    };
    /** @brief On the strand. */
    HostKeyProvider* hostKeyProvider_{nullptr};
    /**
     * @brief The key type and fingerprint trusted for a host, in lower case, and port since the application started.
     *        On the strand.
     */
    std::map<std::pair<std::string, int>, std::string> hostKeysOfThisRun_{};
    std::mutex passwordRequestMutex_{};
    /** @brief At most one, the prompts only run within the strand. */
    std::shared_ptr<PasswordRequest> pendingPasswordRequest_{};
    bool passwordPromptsCancelled_{false};
    /** @brief Stops the FTP connects, a login that runs among them, once shutdown() begins. Thread-safe. */
    std::stop_source connectsStop_{};
    /** @brief Whether the last password, trust or host key prompt got no answer, a failed one aside. On the strand. */
    bool lastPromptDeclined_{false};
    std::unique_ptr<std::thread> addSessionThread_{};
    std::vector<SecureShell::PasswordCacheEntry> pwCache_{};
    /** @brief Proxy passwords by proxy host, port and user, for the run of the application. On the strand. */
    std::map<std::tuple<std::string, std::uint16_t, std::string>, std::string> proxyPasswords_{};
    /// Backups of bulk operations interrupted by lost connection; consumed
    /// by adoptBulkResume on reconnect or evicted via TTL.
    BulkResumeRegistry bulkResumeRegistry_{};
    /** @brief Shared with the queue of every session, so a kept transfer outlives a reconnect. */
    std::shared_ptr<KeptTransferRegistry> keptTransferRegistry_{std::make_shared<KeptTransferRegistry>()};
    /** @brief Outlives the sessions, on the strand. */
    Documents::DocumentStore documents_{Persistence::editorSizeLimitOf(Persistence::EditorOptions{})};
    /** @brief Outlives the sessions, on the strand. */
    std::shared_ptr<Documents::RemoteDocuments> remoteDocuments_;
    /** @brief On the strand. */
    Documents::DocumentBackups documentBackups_;
};

/**
 * @brief The libssh callback that asks the password providers, see SessionManager::askPassword(). Only on the strand of
 *        the SessionManager in the pair of @p userdata, with what the prompt asks for.
 *
 * @return 0 with the password in @p buf, -1 without one.
 */
int askPassDefault(char const* prompt, char* buf, std::size_t length, int echo, int verify, void* userdata) noexcept;