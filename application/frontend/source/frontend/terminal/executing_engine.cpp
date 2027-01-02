#include <frontend/terminal/executing_engine.hpp>
#include <frontend/terminal/executing_channel.hpp>
#include <frontend/nlohmann_compat.hpp>
#include <frontend/terminal/terminal_output.hpp>
#include <log/log.hpp>
#include <utility/output_acknowledger.hpp>

#include <nui/rpc.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <ranges>
#include <string>
#include <unordered_map>
#include <utility>

using namespace std::string_literals;

namespace
{
    /**
     * @brief Ends the process @p processId, which an engine started but is gone before it could take it.
     */
    void exitOrphanedProcess(std::string const& processId)
    {
        Log::info("ExecutingTerminalEngine: ending the process '{}' of a gone engine.", processId);
        Nui::RpcClient::callWithBackChannel("ProcessStore::exit", [](Nui::val) {}, processId);
    }

    /**
     * @brief Sends what a local shell's terminal acknowledges to the backend. Holds it back until the id of the
     *        process is known, output can arrive before the answer to the spawn.
     */
    class ProcessOutputAcknowledgement
    {
      public:
        void acknowledge(std::size_t bytes)
        {
            unsent_ += bytes;
            send();
        }

        void identify(std::string processId)
        {
            processId_ = std::move(processId);
            send();
        }

        /**
         * @brief Acknowledges all output the backend waits for. Output on its way while the shell moved to another
         *        engine reached no terminal, it would hold the shell at its limit for good.
         */
        void acknowledgeEverything()
        {
            acknowledge(std::numeric_limits<std::uint32_t>::max());
        }

      private:
        void send()
        {
            if (processId_.empty() || unsent_ == 0u)
                return;
            const auto bytes =
                std::min<std::size_t>(std::exchange(unsent_, 0u), std::numeric_limits<std::uint32_t>::max());
            Nui::RpcClient::callWithBackChannel(
                "ProcessStore::acknowledgeOutput", [](Nui::val) {}, processId_, static_cast<std::uint32_t>(bytes)
            );
        }

        std::string processId_{};
        std::size_t unsent_{0u};
    };

    std::shared_ptr<Utility::OutputAcknowledger>
    makeOutputAcknowledger(std::shared_ptr<ProcessOutputAcknowledgement> const& target)
    {
        return Utility::OutputAcknowledger::create(
            [target](std::size_t bytes)
            {
                target->acknowledge(bytes);
            }
        );
    }
}

struct ExecutingTerminalEngine::Implementation
{
    ExecutingTerminalEngine::Settings settings;
    std::string engineId;

    std::unordered_map<Ids::ChannelId, ExecutingChannel, Ids::IdHash> channels;
    /**
     * @brief stdout / stderr receptacle names per channel, needed only when a
     *        channel is ejected (so the adopting engine can re-register
     *        handlers at the same names without the backend noticing).
     */
    std::unordered_map<Ids::ChannelId, std::pair<std::string, std::string>, Ids::IdHash> receptacleNames;

    explicit Implementation(ExecutingTerminalEngine::Settings&& settings)
        : settings{std::move(settings)}
        , engineId{Nui::val::global("generateId")().as<std::string>()}
        , channels{}
        , receptacleNames{}
    {}
};

ExecutingTerminalEngine::ExecutingTerminalEngine(Settings settings)
    : impl_{std::make_unique<Implementation>(std::move(settings))}
{}
ExecutingTerminalEngine::~ExecutingTerminalEngine()
{
    if (!moveDetector_.wasMoved())
        dispose([]() {});
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL_NO_DTOR(ExecutingTerminalEngine);

void ExecutingTerminalEngine::open(std::function<void(EngineOpenResult, std::string const&)> onOpen, Log::Toast)
{
    // Local processes need no prior connection — signal success immediately.
    onOpen(EngineOpenResult::Opened, impl_->engineId);
}

void ExecutingTerminalEngine::dispose(std::function<void()> onDisposeComplete)
{
    // Exit every active process. Since each dispose() is async we fire them all and
    // call onDisposeComplete once the last one finishes (or immediately if empty).
    if (impl_->channels.empty())
    {
        onDisposeComplete();
        return;
    }

    auto remaining = std::make_shared<std::size_t>(impl_->channels.size());
    auto complete = std::make_shared<std::function<void()>>(std::move(onDisposeComplete));

    for (auto& [id, chan] : impl_->channels)
    {
        chan.dispose(
            [remaining, complete]()
            {
                if (--(*remaining) == 0)
                    (*complete)();
            }
        );
    }
    impl_->channels.clear();
}

std::string ExecutingTerminalEngine::id() const
{
    // Returns the engine-level ID, not a process UUID.
    // SessionArea::processDied matching will therefore never fire for this engine,
    // which is correct — channel exit is handled per-channel via execTerminalExit_.
    return impl_->engineId;
}

void ExecutingTerminalEngine::createChannel(
    ChannelCreationOptions const& options,
    TerminalOutputHandler handler,
    TerminalOutputHandler errorHandler,
    std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    auto const* execOptions = dynamic_cast<ExecutingChannelCreationOptions const*>(&options);
    if (!execOptions)
    {
        Log::error("ExecutingTerminalEngine::createChannel called without ExecutingChannelCreationOptions");
        onCreated(std::nullopt, "Internal error: missing ExecutingChannelCreationOptions");
        return;
    }

    // Generate a stable local ID for the RPC receptacle names so that stdout/stderr
    // receivers can be registered before ProcessStore::spawn is called, ensuring no
    // output is lost even if the process produces output immediately on start.
    const std::string localId = Nui::val::global("generateId")().as<std::string>();
    const std::string stdoutReceptacle = "execTerminalStdout_" + localId;
    const std::string stderrReceptacle = "execTerminalStderr_" + localId;
    Log::info(
        "ExecutingTerminalEngine::createChannel called, localId={}, stdoutReceptacle={}, stderrReceptacle={}",
        localId,
        stdoutReceptacle,
        stderrReceptacle
    );

    const auto acknowledgement = std::make_shared<ProcessOutputAcknowledgement>();
    const auto acknowledger = makeOutputAcknowledger(acknowledgement);

    // Register stdout receiver. The handler lambda writes decoded data to xterm.js
    // via the TerminalChannel (FrontendSessionManager wires this up).
    auto stdoutReceiver = Nui::RpcClient::autoRegisterFunction(
        stdoutReceptacle,
        [handler, acknowledger](Nui::val val)
        {
            if (!receiveTerminalOutput(val, *acknowledger, handler))
                Log::error("execTerminalStdout received message without data field");
        }
    );

    auto stderrReceiver = Nui::RpcClient::autoRegisterFunction(
        stderrReceptacle,
        [errorHandler, acknowledger](Nui::val val)
        {
            if (!receiveTerminalOutput(val, *acknowledger, errorHandler))
                Log::error("execTerminalStderr received message without data field");
        }
    );

    auto const& execOpts = execOptions->executingOptions;
    auto const& termios = execOptions->termios;

    Nui::val obj = Nui::val::object();
    obj.set("command", execOpts.command.generic_string());

    if (execOpts.arguments)
    {
        Nui::val args = Nui::val::array();
        for (auto const& arg : *execOpts.arguments)
            args.call<void>("push", arg);
        obj.set("arguments", args);
    }
    else
    {
        obj.set("arguments", Nui::val::array());
    }

    if (execOpts.environment)
    {
        Nui::val env = Nui::val::object();
        for (auto const& [key, value] : *execOpts.environment)
            env.set(key.c_str(), value);
        obj.set("environment", env);
    }
    else
    {
        obj.set("environment", Nui::val::object());
    }

    obj.set("defaultExitWaitTimeout", execOpts.exitTimeoutSeconds);
    obj.set("cleanEnvironment", execOpts.cleanEnvironment);
    obj.set("isPty", execOpts.isPty);
    obj.set("acknowledgesOutput", true);
    obj.set("stdout", stdoutReceptacle);
    obj.set("stderr", stderrReceptacle);
    try
    {
        obj.set("termios", asVal(termios));
    }
    catch (std::exception const& exc)
    {
        Log::error("Failed to serialize termios: {}", exc.what());
    }

    // Move the receivers into shared_ptrs so the spawn callback can move them into
    // the channel even though the callback is a std::function (no move-only captures).
    auto sharedStdout = std::make_shared<Nui::RpcClient::AutoUnregister>(std::move(stdoutReceiver));
    auto sharedStderr = std::make_shared<Nui::RpcClient::AutoUnregister>(std::move(stderrReceiver));

    Log::info("ExecutingTerminalEngine: calling ProcessStore::spawn for localId={}", localId);
    Nui::RpcClient::callWithBackChannel(
        "ProcessStore::spawn",
        [this,
            alive = lifetime_.watch(),
            localId,
            stdoutReceptacle,
            stderrReceptacle,
            sharedStdout = std::move(sharedStdout),
            sharedStderr = std::move(sharedStderr),
            acknowledgement,
            onCreated = std::move(onCreated),
            onChannelLoss = std::move(onChannelLoss)](Nui::val val)
        {
            // The engine went while the process started: nobody reads it any more.
            if (alive.expired())
            {
                if (val.hasOwnProperty("id"))
                    exitOrphanedProcess(val["id"].as<std::string>());
                return;
            }
            Log::info("ExecutingTerminalEngine: ProcessStore::spawn response received for localId={}", localId);
            if (!val.hasOwnProperty("id"))
            {
                Log::error(
                    "ProcessStore::spawn did not return an id: {}",
                    val.hasOwnProperty("error") ? val["error"].as<std::string>() : "(no error field)"
                );
                onCreated(std::nullopt, val.hasOwnProperty("error") ? val["error"].as<std::string>() : "spawn failed");
                return;
            }

            const std::string processId = val["id"].as<std::string>();
            Log::info("ExecutingTerminalEngine: spawn succeeded, processId={}", processId);
            acknowledgement->identify(processId);
            const Ids::ChannelId channelId = Ids::makeChannelId(processId);

            // Register the per-process exit receiver.  The backend sends to
            // "execTerminalExit_<processId>" when the process terminates.
            auto exitReceiver = Nui::RpcClient::autoRegisterFunction(
                "execTerminalExit_" + processId,
                [this, channelId, onChannelLoss](Nui::val)
                {
                    Log::info("ExecutingTerminalEngine: process '{}' exited.", channelId.value());
                    onChannelLoss(channelId);
                    impl_->receptacleNames.erase(channelId);
                    impl_->channels.erase(channelId);
                }
            );
            auto sharedExit = std::make_shared<Nui::RpcClient::AutoUnregister>(std::move(exitReceiver));

            // try_emplace is required here (not emplace) because ExecutingChannel is not
            // copy-constructible and the arguments must be perfect-forwarded directly into
            // the in-place construction — an emplace rvalue-piecewise round-trip would
            // attempt a disallowed copy of the AutoUnregister receivers.
            impl_->channels.try_emplace(
                channelId,
                channelId,
                std::move(*sharedStdout),
                std::move(*sharedStderr),
                std::move(*sharedExit),
                impl_->settings.onProcessChange
            );
            impl_->receptacleNames.emplace(channelId, std::make_pair(stdoutReceptacle, stderrReceptacle));

            Log::info(
                "ExecutingTerminalEngine: channel emplace done, calling onCreated for channelId={}", channelId.value()
            );
            onCreated(channelId, "");
        },
        obj
    );
}

void ExecutingTerminalEngine::closeChannel(Ids::ChannelId const& channelId, std::function<void()> onClose)
{
    auto iter = impl_->channels.find(channelId);
    if (iter == impl_->channels.end())
    {
        onClose();
        return;
    }

    iter->second.dispose(lifetime_.guarded(
        [this, channelId, onClose = std::move(onClose)]()
        {
            impl_->channels.erase(channelId);
            onClose();
        }
    ));
}

ChannelInterface* ExecutingTerminalEngine::channel(Ids::ChannelId const& channelId)
{
    auto iter = impl_->channels.find(channelId);
    return iter != impl_->channels.end() ? &iter->second : nullptr;
}

void ExecutingTerminalEngine::setOnProcessChange(
    std::function<void(Ids::ChannelId const&, std::string)> onProcessChange
)
{
    impl_->settings.onProcessChange = std::move(onProcessChange);
}

std::optional<ExecutingTerminalEngine::EjectedChannel>
ExecutingTerminalEngine::ejectChannel(Ids::ChannelId const& channelId)
{
    const auto nameIter = impl_->receptacleNames.find(channelId);
    if (nameIter == impl_->receptacleNames.end())
    {
        Log::warn("ExecutingTerminalEngine::ejectChannel: unknown channel '{}'", channelId.value());
        return std::nullopt;
    }

    EjectedChannel out{
        .processId = channelId,
        .stdoutReceptacle = nameIter->second.first,
        .stderrReceptacle = nameIter->second.second,
    };

    // Removing the channel destroys its ExecutingChannel, which unregisters the
    // stdout/stderr/exit receivers.  The destructor path does NOT send
    // ProcessStore::exit — only dispose() does — so the backend process keeps
    // running, free to be adopted by another engine via adoptChannel.
    impl_->receptacleNames.erase(nameIter);
    impl_->channels.erase(channelId);

    Log::info("ExecutingTerminalEngine: ejected channel '{}'", channelId.value());
    return out;
}

std::vector<ExecutingTerminalEngine::EjectedChannel> ExecutingTerminalEngine::ejectAllChannels()
{
    std::vector<EjectedChannel> out;
    out.reserve(impl_->receptacleNames.size());
    std::ranges::transform(
        impl_->receptacleNames,
        std::back_inserter(out),
        [](auto const& entry) {
            return EjectedChannel{
                .processId = entry.first,
                .stdoutReceptacle = entry.second.first,
                .stderrReceptacle = entry.second.second,
            };
        }
    );
    impl_->receptacleNames.clear();
    impl_->channels.clear();
    Log::info("ExecutingTerminalEngine: ejected {} channels", out.size());
    return out;
}

bool ExecutingTerminalEngine::adoptChannel(
    LocalShellAdoption const& adoption,
    TerminalOutputHandler handler,
    TerminalOutputHandler errorHandler,
    std::function<void(Ids::ChannelId const&)> onChannelLoss
)
{
    if (impl_->channels.contains(adoption.processId))
    {
        Log::error(
            "ExecutingTerminalEngine::adoptChannel: channel '{}' already present — refusing duplicate adoption",
            adoption.processId.value()
        );
        return false;
    }

    const auto acknowledgement = std::make_shared<ProcessOutputAcknowledgement>();
    acknowledgement->identify(adoption.processId.value());
    acknowledgement->acknowledgeEverything();
    const auto acknowledger = makeOutputAcknowledger(acknowledgement);

    // Register fresh handlers at the original receptacle names.  The backend
    // kept calling hub->callRemote(<original-name>, ...) throughout the engine
    // swap; these registrations restore routing.
    auto stdoutReceiver = Nui::RpcClient::autoRegisterFunction(
        adoption.stdoutReceptacle,
        [handler, acknowledger](Nui::val val)
        {
            if (!receiveTerminalOutput(val, *acknowledger, handler))
                Log::error("execTerminalStdout (adopted) received message without data field");
        }
    );

    auto stderrReceiver = Nui::RpcClient::autoRegisterFunction(
        adoption.stderrReceptacle,
        [errorHandler, acknowledger](Nui::val val)
        {
            if (!receiveTerminalOutput(val, *acknowledger, errorHandler))
                Log::error("execTerminalStderr (adopted) received message without data field");
        }
    );

    const auto channelId = adoption.processId;
    auto exitReceiver = Nui::RpcClient::autoRegisterFunction(
        "execTerminalExit_" + channelId.value(),
        [this, channelId, onChannelLoss](Nui::val)
        {
            Log::info("ExecutingTerminalEngine (adopted): process '{}' exited.", channelId.value());
            onChannelLoss(channelId);
            impl_->receptacleNames.erase(channelId);
            impl_->channels.erase(channelId);
        }
    );

    // try_emplace for the same reason as in createChannel — ExecutingChannel is
    // not copy-constructible and the AutoUnregister receivers must flow into
    // the in-place constructor without an intermediate copy.
    impl_->channels.try_emplace(
        channelId,
        adoption,
        std::move(stdoutReceiver),
        std::move(stderrReceiver),
        std::move(exitReceiver),
        impl_->settings.onProcessChange
    );
    impl_->receptacleNames.emplace(
        channelId, std::make_pair(adoption.stdoutReceptacle, adoption.stderrReceptacle)
    );

    Log::info("ExecutingTerminalEngine: adopted channel '{}'", channelId.value());
    return true;
}