#include <frontend/terminal/disconnected_engine.hpp>
#include <log/log.hpp>

#include <unordered_map>
#include <utility>

namespace
{
    class DisconnectedChannel : public ChannelInterface
    {
      public:
        DisconnectedChannel(Ids::ChannelId channelId, std::function<void(std::string const&)> onUserInput)
            : channelId_{std::move(channelId)}
            , onUserInput_{std::move(onUserInput)}
        {}

        void open(
            TerminalOutputHandler,
            TerminalOutputHandler,
            std::function<void(Ids::ChannelId const&)>,
            bool
        ) override
        {}

        void write(std::string const& data) override
        {
            // The input may end the session and this channel with it.
            const auto onUserInput = onUserInput_;
            if (onUserInput)
                onUserInput(data);
        }

        void resize(int, int) override
        {}

        void dispose(std::function<void()> onExit) override
        {
            onExit();
        }

        Ids::ChannelId channelId() const override
        {
            return channelId_;
        }

      private:
        Ids::ChannelId channelId_;
        std::function<void(std::string const&)> onUserInput_;
    };
}

struct DisconnectedEngine::Implementation
{
    Settings settings;
    std::unordered_map<Ids::ChannelId, DisconnectedChannel, Ids::IdHash> channels{};
};

DisconnectedEngine::DisconnectedEngine(Settings settings)
    : impl_{std::make_unique<Implementation>(Implementation{.settings = std::move(settings)})}
{}

DisconnectedEngine::~DisconnectedEngine() = default;

void DisconnectedEngine::open(
    std::function<void(EngineOpenResult, std::string const&)> onOpen,
    [[maybe_unused]] Log::Toast failureToast
)
{
    onOpen(EngineOpenResult::Opened, "without a connection");
}

std::string DisconnectedEngine::engineName() const
{
    return impl_->settings.engineName;
}

void DisconnectedEngine::dispose(std::function<void()> onDisposeComplete)
{
    onDisposeComplete();
}

void DisconnectedEngine::createChannel(
    ChannelCreationOptions const&,
    TerminalOutputHandler,
    TerminalOutputHandler,
    std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
    std::function<void(Ids::ChannelId const&)>
)
{
    auto& terminalCount = impl_->settings.terminalCount;
    if (terminalCount == 0u)
    {
        Log::warn("No terminal can be created, the connection is lost");
        return onCreated(std::nullopt, "Cannot create channel, connection is lost");
    }
    if (terminalCount)
        --*terminalCount;
    const auto channelId = Ids::generateChannelId();
    impl_->channels.emplace(channelId, DisconnectedChannel{channelId, impl_->settings.onUserInput});
    onCreated(channelId, "");
}

void DisconnectedEngine::closeChannel(Ids::ChannelId const& channelId, std::function<void()> onClose)
{
    impl_->channels.erase(channelId);
    onClose();
}

ChannelInterface* DisconnectedEngine::channel(Ids::ChannelId const& channelId)
{
    const auto found = impl_->channels.find(channelId);
    return found == impl_->channels.end() ? nullptr : &found->second;
}
