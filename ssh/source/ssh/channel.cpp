#include <ssh/channel.hpp>
#include <ssh/session.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <string_view>
#include <utility>

namespace SecureShell
{
    Channel::Channel(
        Session* owner,
        std::unique_ptr<RemoteIo::ProcessingStrand> strand,
        std::unique_ptr<ssh::Channel> channel
    )
        : owner_{owner}
        , strand_{std::move(strand)}
        , channel_{std::move(channel)}
    {}
    Channel::~Channel()
    {
        /* close makes no sense, since this lives in a shared_ptr and will only ever end here when it was already
         * removed */
    }
    bool Channel::close(bool isBackElement)
    {
        if (strand_->isFinalized())
            return false;

        // Dont call on exit, its expected now and onExit is used for connection loss.
        closing_ = true;

        return strand_
            ->pushFinalPromiseTask(
                [this, isBackElement]()
                {
                    removeCallbacks();
                    if (channel_ && channel_->isOpen())
                    {
                        channel_->sendEof();
                        channel_->close();
                    }
                    channel_.reset();
                    owner_->channelRemoveItself(this, isBackElement);
                    return true;
                }
            )
            .get();
    }
    bool Channel::write(std::string data)
    {
        return strand_->pushTask(
            [this, data = std::move(data)]()
            {
                if (channel_)
                    channel_->write(data.data(), data.size());
            }
        );
    }
    std::future<int> Channel::resizePty(int cols, int rows)
    {
        auto promise = std::make_shared<std::promise<int>>();
        if (!strand_->pushTask(
                [this, cols, rows, promise]()
                {
                    if (channel_)
                        promise->set_value(channel_->changePtySize(cols, rows));
                    else
                        promise->set_value(SSH_ERROR);
                }
            ))
        {
            promise->set_value(SSH_ERROR);
        }
        return promise->get_future();
    }
    int Channel::onData(ssh_session, ssh_channel, void* data, uint32_t length, int isStderr, void* self) noexcept
    {
        auto* channel = static_cast<Channel*>(self);
        if (channel->closing_ || channel->handlerException_)
            return static_cast<int>(length);
        // What is not taken stays in the buffer of libssh, the read task passes it on once acknowledged.
        const auto passing = std::min<std::size_t>(length, channel->outputAvailable());
        try
        {
            channel->passOutput(std::string_view{static_cast<char const*>(data), passing}, isStderr != 0);
        }
        catch (...)
        {
            channel->handlerException_ = std::current_exception();
            channel->strand_->wake();
            return static_cast<int>(length);
        }
        return static_cast<int>(passing);
    }
    std::size_t Channel::outputAvailable() const noexcept
    {
        if (!outputCredit_)
            return std::numeric_limits<std::size_t>::max();
        return outputCredit_->available();
    }
    void Channel::passOutput(std::string_view text, bool isStderr)
    {
        auto const& handler = isStderr ? onStderr_ : onStdout_;
        std::size_t passed = 0u;
        while (passed < text.size())
        {
            const auto piece = text.substr(passed, readBufferSize);
            if (outputCredit_)
                outputCredit_->spend(piece.size());
            handler(std::string{piece});
            passed += piece.size();
        }
    }
    void Channel::acknowledgeOutput(std::size_t bytes)
    {
        if (!outputCredit_)
            return;
        outputCredit_->acknowledge(bytes);
        strand_->wake();
    }
    void Channel::rethrowHandlerException()
    {
        if (handlerException_)
            std::rethrow_exception(std::exchange(handlerException_, nullptr));
    }
    void Channel::onEnd(ssh_session, ssh_channel, void* self) noexcept
    {
        // Seen while another task read the socket: the read task reports it in the next cycle.
        static_cast<Channel*>(self)->strand_->wake();
    }
    void Channel::registerCallbacks()
    {
        callbacks_ = {};
        callbacks_.userdata = this;
        callbacks_.channel_data_function = &Channel::onData;
        callbacks_.channel_eof_function = &Channel::onEnd;
        callbacks_.channel_close_function = &Channel::onEnd;
        ssh_callbacks_init(&callbacks_);
        callbacksRegistered_ = ssh_set_channel_callbacks(channel_->getCChannel(), &callbacks_) == SSH_OK;
    }
    void Channel::removeCallbacks()
    {
        if (callbacksRegistered_ && channel_)
            ssh_remove_channel_callbacks(channel_->getCChannel(), &callbacks_);
        callbacksRegistered_ = false;
    }
    RemoteIo::ProcessingThread::PermanentTaskStatus Channel::readTask()
    {
        using enum RemoteIo::ProcessingThread::PermanentTaskStatus;
        rethrowHandlerException();
        if (!onStdout_ || !onStderr_ || !onExit_ || !channel_)
            return Done;

        if (!callbacksRegistered_)
            registerCallbacks();

        // Waits for an acknowledgement, which wakes the thread. The output of the server waits in libssh, read by
        // whichever other task reads the socket.
        if (outputAvailable() == 0u)
            return Idle;

        // Reads the socket without waiting. Output then reaches the callbacks; the buffer holds what arrived before
        // they were registered and what they left there while the output waited for an acknowledgement.
        auto readOne = [this](bool stdout_)
        {
            auto rdy = ssh_channel_poll_timeout(channel_->getCChannel(), 0, stdout_ ? 0 : 1);
            if (rdy < 0)
                return -1;

            auto toRead = std::min({readBufferSize, static_cast<std::size_t>(rdy), outputAvailable()});
            while (toRead > 0u)
            {
                const auto bytesRead = ssh_channel_read(
                    channel_->getCChannel(), readBuffer_.data(), static_cast<std::uint32_t>(toRead), stdout_ ? 0 : 1
                );
                if (bytesRead <= 0)
                    return -1;

                passOutput(std::string_view{readBuffer_.data(), static_cast<std::size_t>(bytesRead)}, !stdout_);

                rdy -= std::min(rdy, bytesRead);
                toRead = std::min({readBufferSize, static_cast<std::size_t>(rdy), outputAvailable()});
            }
            return rdy;
        };

        const auto ended = readOne(true) < 0 || readOne(false) < 0;
        // libssh may have called onData() from the reads above.
        rethrowHandlerException();
        if (ended)
        {
            removeCallbacks();
            if (!closing_ && !owner_->cutOff_)
                onExit_();
            return Done;
        }
        if (outputAvailable() == 0u)
            return Idle;
        // Without callbacks output read by other calls waits in the buffer, which only polling finds.
        return callbacksRegistered_ ? AwaitInput : Poll;
    }
    std::expected<void, std::string> Channel::startReading(
        std::function<void(std::string const&)> onStdout,
        std::function<void(std::string const&)> onStderr,
        std::function<void()> onExit,
        std::optional<std::size_t> unacknowledgedLimit
    )
    {
        onStdout_ = std::move(onStdout);
        onStderr_ = std::move(onStderr);
        onExit_ = std::move(onExit);
        if (unacknowledgedLimit)
            outputCredit_.emplace(*unacknowledgedLimit);

        auto [success, id] = strand_->pushPermanentTask(
            std::function<RemoteIo::ProcessingThread::PermanentTaskStatus()>{
                [this]()
                {
                    return readTask();
                }
            }
        );
        if (!success)
            return std::unexpected{std::string{"The task that reads the channel was refused"}};
        return {};
    }
}
