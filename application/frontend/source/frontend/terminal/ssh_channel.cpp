#include <frontend/terminal/ssh_channel.hpp>

#include <log/log.hpp>

#include <fmt/format.h>

#include <cstdint>

SshChannel::SshChannel(Ids::SessionId sessionId, Ids::ChannelId channelId)
    : stdoutReceiver_{}
    , stderrReceiver_{}
    , onExitReceiver_{}
    , sshChannelId_{channelId}
    , sshSessionId_{std::move(sessionId)}
    , stdoutHandler_{}
    , stderrHandler_{}
    , outputAcknowledger_{}
{}

SshChannel::~SshChannel() = default;

void SshChannel::open(
    TerminalOutputHandler onStdout,
    TerminalOutputHandler onStderr,
    std::function<void(Ids::ChannelId const&)> onExit,
    bool fileMode
)
{
    if (!fileMode)
    {
        stdoutHandler_ = std::move(onStdout);
        stderrHandler_ = std::move(onStderr);
        outputAcknowledger_ = Utility::OutputAcknowledger::create(
            [sessionId = sshSessionId_, channelId = sshChannelId_](std::size_t bytes)
            {
                Nui::RpcClient::callWithBackChannel(
                    fmt::format("Session::{}::Channel::acknowledgeOutput", sessionId.value()),
                    [](Nui::val) {},
                    channelId.value(),
                    static_cast<std::uint32_t>(bytes)
                );
            }
        );

        stdoutReceiver_ = Nui::RpcClient::autoRegisterFunction(
            "sshTerminalStdout_" + sshChannelId_.value(),
            [this, acknowledger = outputAcknowledger_](Nui::val val)
            {
                if (!receiveTerminalOutput(val, *acknowledger, stdoutHandler_))
                    Log::info("sshTerminalStdout_" + sshChannelId_.value() + " received an empty message");
            }
        );

        stderrReceiver_ = Nui::RpcClient::autoRegisterFunction(
            "sshTerminalStderr_" + sshChannelId_.value(),
            [this, acknowledger = outputAcknowledger_](Nui::val val)
            {
                if (!receiveTerminalOutput(val, *acknowledger, stderrHandler_))
                    Log::error("sshTerminalStderr_" + sshChannelId_.value() + " received an empty message");
            }
        );

        onExitReceiver_ = Nui::RpcClient::autoRegisterFunction(
            "sshTerminalOnExit_" + sshChannelId_.value(),
            [onExit, sshChannelId = sshChannelId_](Nui::val)
            {
                if (onExit)
                    onExit(sshChannelId);
            }
        );
    }
}
void SshChannel::write(std::string const& data)
{
    Nui::RpcClient::callWithBackChannel(
        fmt::format("Session::{}::Channel::write", sshSessionId_.value()),
        [](Nui::val)
        {
            // TODO: handle error
        },
        sshChannelId_.value(),
        Nui::val::global("encodeUtf8Base64")(data).as<std::string>()
    );
}
void SshChannel::resize(int cols, int rows)
{
    Nui::RpcClient::callWithBackChannel(
        fmt::format("Session::{}::Channel::ptyResize", sshSessionId_.value()),
        [](Nui::val)
        {
            // TODO: handle error
        },
        sshChannelId_.value(),
        cols,
        rows
    );
}
void SshChannel::dispose(std::function<void()> onExit)
{
    Nui::RpcClient::callWithBackChannel(
        fmt::format("Session::{}::Channel::close", sshSessionId_.value()),
        [onExit = std::move(onExit)](Nui::val)
        {
            onExit();
        },
        sshChannelId_.value()
    );
}