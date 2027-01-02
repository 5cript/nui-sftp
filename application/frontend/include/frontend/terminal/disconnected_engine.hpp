#pragma once

#include <frontend/terminal/terminal_engine.hpp>
#include <ids/ids.hpp>

#include <roar/detail/pimpl_special_functions.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>

/**
 * @brief The engine of a session whose server is gone. Its terminals show what the lost ones showed, nothing runs in
 *        them and what the user types only goes to a callback.
 */
class DisconnectedEngine : public TerminalEngine
{
  public:
    struct Settings
    {
        /** @brief The name of the engine that lost its connection, which decides the layout of the session. */
        std::string engineName{};
        /**
         * @brief How many terminals the lost session had. Only those open again, a new one needs the server. Nothing
         *        when it had no layout yet, then each one of its layout opens.
         */
        std::optional<std::size_t> terminalCount{};
        std::function<void(std::string const& input)> onUserInput{};
    };

    explicit DisconnectedEngine(Settings settings);
    ROAR_PIMPL_SPECIAL_FUNCTIONS_NO_MOVE(DisconnectedEngine);

    void open(std::function<void(EngineOpenResult, std::string const&)> onOpen, Log::Toast failureToast) override;
    std::string engineName() const override;
    void dispose(std::function<void()> onDisposeComplete) override;
    void createChannel(
        ChannelCreationOptions const& options,
        TerminalOutputHandler handler,
        TerminalOutputHandler errorHandler,
        std::function<void(std::optional<Ids::ChannelId> const&, std::string const& info)> onCreated,
        std::function<void(Ids::ChannelId const&)> onChannelLoss
    ) override;
    void closeChannel(Ids::ChannelId const& channelId, std::function<void()> onClose = []() {}) override;
    ChannelInterface* channel(Ids::ChannelId const& channelId) override;
    bool runsShells() const override
    {
        return false;
    }

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
