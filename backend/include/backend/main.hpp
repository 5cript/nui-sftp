#pragma once

#include <backend/app_close.hpp>
#include <backend/ftp/ftp_engine_context.hpp>
#include <backend/process/process_store.hpp>
#include <backend/session_manager.hpp>
#include <persistence/state_holder.hpp>
#include <backend/rpc_filesystem.hpp>
#include <backend/rpc_system.hpp>
#include <backend/ftp/certificate_trust_prompter.hpp>
#include <backend/password/password_prompter.hpp>
#include <backend/ssh/host_key_prompter.hpp>
#include <backend/theme_finder.hpp>
#include <backend/program_options.hpp>
#include <backend/opener.hpp>
#include <command-store/command_store.hpp>
#include <command-store/command_store_rpc.hpp>
#include <remote_io/async/processing_thread.hpp>
#include <events/app_wide_events.hpp>
#include <nui-file-explorer/support/default_places.hpp>
#ifdef _WIN32
#    include <nui-file-explorer/support/windows_drives.hpp>
#endif

#include <boost/asio/steady_timer.hpp>
#include <nui/core.hpp>
#include <nui/rpc.hpp>
#include <nui/window.hpp>
#include <roar/mime_type.hpp>
#include <efsw/efsw.hpp>

#include <filesystem>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

class ForkPool;

class Main
{
  public:
    Main(ProgramOptions options, ForkPool* forkPool = nullptr);
    ~Main();

    Main(Main const&) = delete;
    Main& operator=(Main const&) = delete;
    Main(Main&&) = delete;
    Main& operator=(Main&&) = delete;

    void registerRpc();
    void show();
    void startChildSignalTimer();

  private:
    void registerInitialWarningGetter();
    void registerVersionGetter();
    void registerDevToolsGetter();
    void registerAppClose();
    void registerCommandStore();
    void onRpcAlive();

  private:
    std::atomic_bool shuttingDown_;
    /** @brief Started with --enable-dev-tools, or a debug build. Gates the frontend automation hooks. */
    bool devToolsEnabled_;
    std::filesystem::path programDir_;
    Persistence::StateHolder stateHolder_;
    struct LoggerSetup
    {
        LoggerSetup(Persistence::StateHolder& stateHolder);
    } loggerSetup_;
    /**
     * @brief Made once the state is loaded. Destroyed after the session manager, whose shutdown() closes the FTP
     *        sessions, and after the window joined its pool, where a handler may still hold an FTP file system: its
     *        strands must not outlive these threads.
     */
    std::unique_ptr<FtpEngineContext> ftpEngine_;
    /** @brief Answers the window's close requests. Outlives the window, which asks it. */
    AppClose appClose_;
    Nui::Window window_;
    Nui::RpcHub hub_;
    std::unique_ptr<Opener> opener_;
    /**
     * @brief The saved openRiskyFiles setting, written on the thread that saves the state and read by RpcFilesystem.
     */
    std::atomic<Persistence::RiskyFilePolicy> riskyFilePolicy_;
    std::unique_ptr<RpcFilesystem> rpcFilesystem_;
    std::unique_ptr<RpcSystem> rpcSystem_;
    ProcessStore processes_;
    PasswordPrompter prompter_;
    std::shared_ptr<FtpConnect::CertificateTrustStore> trustStore_;
    CertificateTrustPrompter trustPrompter_;
    HostKeyPrompter hostKeyPrompter_;
    std::optional<CommandStore::Store> commandStore_;
    /** @brief StoreRpc, or UnavailableStoreRpc when the store could not be opened. */
    std::unique_ptr<RpcHelper::StrandRpc> commandStoreRpc_;

    std::shared_ptr<SessionManager> sshSessionManager_;
    boost::asio::steady_timer childSignalTimer_;
    // for display later in UI
    Persistence::LoadWarnings initialPersistenceLoadWarnings_;
    AppWideEvents events_;
    ThemeFinder themeFinder_;
    std::once_flag rpcAliveOnce_;

    std::unique_ptr<NuiFileExplorer::DefaultPlacesProvider> defaultPlacesProvider_;
#ifdef _WIN32
    std::unique_ptr<NuiFileExplorer::WindowsDrivesProvider> windowsDrivesProvider_;
#endif

    struct PlatformSpecifics;
    std::unique_ptr<PlatformSpecifics> platformSpecifics_;
};