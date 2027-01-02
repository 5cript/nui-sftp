#include <frontend/terminal/remote_engine_factory.hpp>
#include <frontend/terminal/ftp_engine.hpp>
#include <frontend/terminal/ssh_engine.hpp>
#include <log/log.hpp>

#include <nui/rpc.hpp>

#include <utility>
#include <variant>

std::unique_ptr<TerminalEngine> makeRemoteTerminalEngine(
    Persistence::SessionOptions const& options,
    Ids::WorkspaceId const& workspaceId,
    std::function<void()> onConnectionLoss
)
{
    if (std::holds_alternative<Persistence::SshSessionOptions>(options.engine))
    {
        return std::make_unique<SshTerminalEngine>(SshTerminalEngine::Settings{
            .sessionOptions = options,
            .workspaceId = workspaceId,
            .onConnectionLoss = std::move(onConnectionLoss),
        });
    }
    if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
    {
        return std::make_unique<FtpTerminalEngine>(FtpTerminalEngine::Settings{
            .options = *ftp,
            .workspaceId = workspaceId,
            .onConnectionLoss = std::move(onConnectionLoss),
        });
    }
    return nullptr;
}

EngineOpenResult connectFailureOf(Nui::val const& reply)
{
    if (reply.hasOwnProperty("cancelled") && reply["cancelled"].as<bool>())
        return EngineOpenResult::LoginCancelled;
    return EngineOpenResult::Failed;
}

void disconnectOrphanedSession(Ids::SessionId const& sessionId)
{
    Log::info("Disconnecting session '{}', its engine is gone", sessionId.value());
    Nui::val parameters = Nui::val::object();
    parameters.set("sessionId", sessionId.value());
    Nui::RpcClient::callWithBackChannel("SessionManager::disconnect", [](Nui::val) {}, parameters);
}
