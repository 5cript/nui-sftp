#include <frontend/terminal/ssh_engine.hpp>
#include <frontend/terminal/remote_engine_factory.hpp>
#include <frontend/nlohmann_compat.hpp>
#include <log/log.hpp>

#include <nui/utility/scope_exit.hpp>
#include <nui/frontend/val.hpp>
#include <nui/rpc.hpp>

using namespace std::string_literals;

struct SshTerminalEngine::Implementation
{
    SshTerminalEngine::Settings settings;
    Ids::SessionId sshSessionId;
    std::unordered_map<Ids::ChannelId, SshChannel, Ids::IdHash> channels;
    Nui::RpcClient::AutoUnregister onDisconnectReceiver_;
    bool wasDisposed;
    bool blockedByDestruction;

    Implementation(SshTerminalEngine::Settings&& settings)
        : settings{std::move(settings)}
        , sshSessionId{}
        , channels{}
        , onDisconnectReceiver_{}
        , wasDisposed{false}
        , blockedByDestruction{false}
    {}
};

SshTerminalEngine::SshTerminalEngine(Settings settings)
    : impl_{std::make_unique<Implementation>(std::move(settings))}
{}

void SshTerminalEngine::setOnConnectionLoss(std::function<void()> onConnectionLoss)
{
    impl_->settings.onConnectionLoss = std::move(onConnectionLoss);
}
SshTerminalEngine::~SshTerminalEngine()
{
    if (!moveDetector_.wasMoved() && !impl_->wasDisposed)
    {
        // Does not do channel close chain, but quick-kills the session.
        Log::info("Disconnecting from destructor");
        disconnect([]() {});
    }
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL_NO_DTOR(SshTerminalEngine);

void SshTerminalEngine::open(std::function<void(EngineOpenResult, std::string const&)> onOpen, Log::Toast failureToast)
{
    if (impl_->blockedByDestruction)
    {
        Log::error("Blocked by destruction");
        return onOpen(EngineOpenResult::Failed, "Blocked by destruction");
    }

    Nui::val obj = Nui::val::object();
    obj.set("workspaceId", impl_->settings.workspaceId.value());
    obj.set("engineOptions", asVal(std::get<Persistence::SshSessionOptions>(impl_->settings.sessionOptions.engine)));
    obj.set("showFailureToast", failureToast == Log::Toast::Show);

    Nui::RpcClient::callWithBackChannel(
        "SessionManager::connect",
        [this, alive = lifetime_.watch(), onOpen = std::move(onOpen), failureToast](Nui::val val)
        {
            // The session was ended while it connected: nobody waits for the outcome any more.
            if (alive.expired() || impl_->wasDisposed)
            {
                if (val.hasOwnProperty("id"))
                    disconnectOrphanedSession(Ids::makeSessionId(val["id"].as<std::string>()));
                return;
            }
            if (!val.hasOwnProperty("id"))
            {
                // The user cancelled the login, which needs no message.
                if (const auto result = connectFailureOf(val); result == EngineOpenResult::LoginCancelled)
                    return onOpen(result, "");
                Log::error(failureToast, "SessionManager::connect callback did not return an id");
                std::string error = "";
                if (val.hasOwnProperty("error"))
                    error = val["error"].as<std::string>();
                return onOpen(connectFailureOf(val), error);
            }
            impl_->sshSessionId = Ids::makeSessionId(val["id"].as<std::string>());
            onSuccessfulOpen();
            onOpen(EngineOpenResult::Opened, "");
        },
        obj
    );
}

void SshTerminalEngine::onSuccessfulOpen()
{
    impl_->onDisconnectReceiver_ = Nui::RpcClient::autoRegisterFunction(
        fmt::format("Session::{}::onDisconnect", impl_->sshSessionId.value()),
        [this](Nui::val)
        {
            Log::info("SSH session '{}' disconnected", impl_->sshSessionId.value());
            disconnect([]() {}, true);
        }
    );
}

void SshTerminalEngine::disconnect(std::function<void()> onDisconnect, bool byLossOfConnection)
{
    if (impl_->wasDisposed)
        return onDisconnect();

    impl_->wasDisposed = true;
    // The backend has no session before the connect came through, and it would only answer after that connect.
    if (!byLossOfConnection && !impl_->sshSessionId.isValid())
        return onDisconnect();

    Log::info("Disconnecting session: {}", impl_->sshSessionId.value());
    if (!byLossOfConnection)
    {
        Nui::val parameters = Nui::val::object();
        parameters.set("sessionId", impl_->sshSessionId.value());
        Nui::RpcClient::callWithBackChannel(
            "SessionManager::disconnect",
            [onDisconnect = std::move(onDisconnect)](Nui::val)
            {
                // TODO: handle error
                Log::info("Frontend SshEngine: Disconnected");
                onDisconnect();
            },
            parameters
        );
    }
    else
    {
        Log::info("Frontend SshEngine: Disconnected by loss of connection.");
        onDisconnect();
        if (impl_->settings.onConnectionLoss)
            impl_->settings.onConnectionLoss();
    }
}

void SshTerminalEngine::createChannelImpl(
    TerminalOutputHandler handler,
    TerminalOutputHandler errorHandler,
    std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss,
    bool fileMode
)
{
    if (impl_->blockedByDestruction)
    {
        Log::error("Blocked by destruction");
        return onCreated(std::nullopt, "Blocked by destruction");
    }

    Nui::val obj = Nui::val::object();
    obj.set("engineOptions", asVal(std::get<Persistence::SshSessionOptions>(impl_->settings.sessionOptions.engine)));
    obj.set("termios", asVal(impl_->settings.sessionOptions.termios.value()));
    obj.set("fileMode", fileMode);

    Log::info("Creating {} channel for session '{}'", fileMode ? "sftp" : "pty", impl_->sshSessionId.value());
    Nui::RpcClient::callWithBackChannel(
        fmt::format("Session::{}::Channel::create", impl_->sshSessionId.value()),
        lifetime_.guarded(
            [this,
                onCreated = std::move(onCreated),
                handler = std::move(handler),
                errorHandler = std::move(errorHandler),
                onChannelLoss = std::move(onChannelLoss),
                fileMode](Nui::val val)
            {
                if (val.hasOwnProperty("error"))
                {
                    Log::error("Failed to create channel: {}", val["error"].as<std::string>());
                    onCreated(std::nullopt, val["error"].as<std::string>());
                    return;
                }

                if (!val.hasOwnProperty("id"))
                {
                    Log::error("Session::Channel::create callback did not return an id");
                    onCreated(std::nullopt, "Session::Channel::create callback did not return an id");
                    return;
                }

                const auto channelId = Ids::makeChannelId(val["id"].as<std::string>());
                [[maybe_unused]] const auto [iter, _] =
                    impl_->channels.emplace(channelId, SshChannel{impl_->sshSessionId, channelId});

                // Creates recepticals for stdout/stderr
                iter->second.open(handler, errorHandler, onChannelLoss, fileMode);

                if (!fileMode)
                {
                    Nui::RpcClient::callWithBackChannel(
                        fmt::format("Session::{}::Channel::startReading", impl_->sshSessionId.value()),
                        lifetime_.guarded(
                            [this, channelId, onCreated](Nui::val val)
                            {
                                if (val.hasOwnProperty("error"))
                                {
                                    Log::error("Failed to start reading: {}", val["error"].as<std::string>());
                                    closeChannel(channelId, []() {});
                                    onCreated(std::nullopt, val["error"].as<std::string>());
                                    return;
                                }
                                Log::info("Started reading: {}", channelId.value());
                                onCreated(channelId, "Started reading successfully");
                            }
                        ),
                        channelId.value()
                    );
                }
                else
                {
                    onCreated(channelId, "Started reading successfully");
                }
            }
        ),
        obj
    );
}

void SshTerminalEngine::createChannel(
    ChannelCreationOptions const& /*options*/,
    TerminalOutputHandler handler,
    TerminalOutputHandler errorHandler,
    std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    createChannelImpl(
        std::move(handler), std::move(errorHandler), std::move(onCreated), std::move(onChannelLoss), false
    );
}

void SshTerminalEngine::createFileChannel(
    std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated
)
{
    // TODO: onChannelLoss for sftp channel should do something
    createChannelImpl(
        [](std::string const&, Utility::OutputReceipt) {},
        [](std::string const&, Utility::OutputReceipt) {},
        std::move(onCreated),
        [](Ids::ChannelId const&) {},
        true
    );
}

void SshTerminalEngine::closeFileChannel(Ids::ChannelId const& channelId, std::function<void()> onClosed)
{
    closeChannel(channelId, std::move(onClosed));
}

Ids::SessionId SshTerminalEngine::sessionId() const
{
    return impl_->sshSessionId;
}

void SshTerminalEngine::dispose(std::function<void()> onDisposeComplete)
{
    if (impl_->blockedByDestruction)
    {
        Log::error("SshTerminalEngine, dispose already in progress");
        return;
    }
    Log::info("Disposing SshTerminalEngine");
    impl_->blockedByDestruction = true;
    // dont destroy channels, host process already cleans up
    disconnect(std::move(onDisposeComplete));
}

void SshTerminalEngine::closeChannel(Ids::ChannelId const& channelId, std::function<void()> onChannelClosed)
{
    Log::info("SshTerminalEngine: Closing channel: {}", channelId.value());
    if (auto channel = impl_->channels.find(channelId); channel != impl_->channels.end())
    {
        channel->second.dispose(lifetime_.guarded(
            [this, channelId, onChannelClosed = std::move(onChannelClosed)]()
            {
                impl_->channels.erase(channelId);
                onChannelClosed();
            }
        ));
    }
    else
    {
        Log::error("Failed to close channel (could not find it): {}", channelId.value());
        onChannelClosed();
    }
}
SshChannel* SshTerminalEngine::channel(Ids::ChannelId const& channelId)
{
    if (auto channel = impl_->channels.find(channelId); channel != impl_->channels.end())
    {
        return &channel->second;
    }
    return nullptr;
}