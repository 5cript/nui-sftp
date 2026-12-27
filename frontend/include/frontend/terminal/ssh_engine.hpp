#pragma once

#include <frontend/terminal/terminal_output.hpp>
#include <frontend/terminal/terminal_engine.hpp>
#include <frontend/terminal/ssh_channel.hpp>
#include <roar/detail/pimpl_special_functions.hpp>
#include <persistence/state/session_options.hpp>
#include <frontend/terminal/ssh_channel.hpp>
#include <nui/utility/move_detector.hpp>
#include <ids/id.hpp>
#include <utility/lifetime_token.hpp>

#include <memory>
#include <string>

class SshTerminalEngine
    : public TerminalEngine
    , public RemoteSessionEngine
{
  public:
    struct Settings
    {
        Persistence::SessionOptions sessionOptions;
        /** @brief The workspace the session is a connection of. */
        Ids::WorkspaceId workspaceId;
        std::function<void()> onConnectionLoss;
    };

  public:
    SshTerminalEngine(Settings settings);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(SshTerminalEngine);

    /**
     * @brief Connects to the server, see TerminalEngine::open. The backend logs its connect errors with
     *        @p failureToast too.
     */
    void open(std::function<void(EngineOpenResult, std::string const&)> onOpen, Log::Toast failureToast) override;

    /**
     * @brief Spawns an SSH shell channel. @p options is unused — SSH reads
     *        all relevant state from the session-level settings captured at
     *        engine construction.
     */
    void createChannel(
        ChannelCreationOptions const& options,
        TerminalOutputHandler handler,
        TerminalOutputHandler errorHandler,
        std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
        std::function<void(Ids::ChannelId const&)> onChannelLoss
    ) override;

    /**
     * @brief Opens an SFTP channel, see RemoteSessionEngine::createFileChannel.
     */
    void createFileChannel(
        std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated
    ) override;
    void closeFileChannel(Ids::ChannelId const& channelId, std::function<void()> onClosed) override;

    void closeChannel(Ids::ChannelId const& channelId, std::function<void()> onChannelClosed = []() {}) override;
    SshChannel* channel(Ids::ChannelId const& channelId) override;
    std::string stealChannelTerminal(Ids::ChannelId const& channelId);

    void dispose(std::function<void()> onDisposeComplete) override;
    std::string engineName() const override
    {
        return "ssh";
    }

    RemoteSessionEngine* remoteSession() override
    {
        return this;
    }

    Ids::SessionId sessionId() const override;

    /**
     * @brief Swap in a new onConnectionLoss callback.  Used when a ProtoSession
     *        is adopted into a Session — ProtoSession binds a minimal handler
     *        while the engine is being opened, and the adopting Session
     *        replaces it with its own onTerminalConnectionLoss so the full UI
     *        (lost-connection overlay, in-session reconnect widget) reacts to
     *        a later transport drop.
     */
    void setOnConnectionLoss(std::function<void()> onConnectionLoss) override;

  private:
    void disconnect(std::function<void()> onDisconnect, bool byLossOfConnection = false);

    void onSuccessfulOpen();

    void createChannelImpl(
        TerminalOutputHandler handler,
        TerminalOutputHandler errorHandler,
        std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
        std::function<void(Ids::ChannelId const&)> onChannelLoss,
        bool fileMode
    );

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
    Nui::MoveDetector moveDetector_;
    /**
     * @brief Tells the reply of a connect that this engine is gone.
     */
    Utility::LifetimeToken lifetime_{};
};