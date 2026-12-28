#include <ssh/copy_channel.hpp>
#include <ssh/sftp_error_conversion.hpp>
#include <log/log.hpp>

#include <libssh/sftp.h>

#include <fmt/format.h>

#include <algorithm>
#include <cassert>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace SecureShell
{
    namespace
    {
        /** @brief The part of a mode that tells the type of the file, and its value for a regular file. */
        constexpr std::uint32_t modeTypeMask = 0170000u;
        constexpr std::uint32_t modeRegularFile = 0100000u;

        /** @brief What a file has while it is written, its own permissions follow with the last requests. */
        constexpr auto permissionsWhileCopying = std::filesystem::perms::owner_read | std::filesystem::perms::owner_write;

        /**
         * @brief Keeps the libssh calls of a scope from waiting for the server.
         */
        class WithoutWaiting
        {
          public:
            explicit WithoutWaiting(ssh_session session)
                : session_{session}
                , wasBlocking_{ssh_is_blocking(session)}
            {
                ssh_set_blocking(session_, 0);
            }
            ~WithoutWaiting()
            {
                ssh_set_blocking(session_, wasBlocking_);
            }
            WithoutWaiting(WithoutWaiting const&) = delete;
            WithoutWaiting& operator=(WithoutWaiting const&) = delete;
            WithoutWaiting(WithoutWaiting&&) = delete;
            WithoutWaiting& operator=(WithoutWaiting&&) = delete;

          private:
            ssh_session session_;
            int wasBlocking_;
        };

        RemoteIo::RemoteError protocolViolation(std::string message)
        {
            return RemoteIo::RemoteError{
                .kind = RemoteIo::RemoteErrorKind::ProtocolViolation,
                .protocol = RemoteIo::Protocol::Sftp,
                .message = std::move(message),
            };
        }

        RemoteIo::RemoteError errorOfStatus(SftpStatusAnswer const& status, Paths::RemotePath const& path)
        {
            const auto code = static_cast<int>(status.code);
            const auto reason = status.message.empty() ? SftpError::sftpErrorToComprehensible(code) : status.message;
            return toRemoteError(
                SftpError{.message = fmt::format("'{}': {}", path.value(), reason), .sftpError = code}
            );
        }

        RemoteIo::RemoteError truncatedError(std::string message)
        {
            return RemoteIo::RemoteError{
                .kind = RemoteIo::RemoteErrorKind::Truncated,
                .protocol = RemoteIo::Protocol::Sftp,
                .message = std::move(message),
            };
        }

        /**
         * @brief The time as SFTP carries it, whole seconds from 1970 to 2106.
         */
        std::optional<std::uint32_t> sftpTimeOf(RemoteIo::CopyFile const& operation)
        {
            if (!operation.modificationTime)
                return std::nullopt;
            const auto seconds =
                std::chrono::floor<std::chrono::seconds>(operation.modificationTime->time_since_epoch()).count();
            if (std::in_range<std::uint32_t>(seconds))
                return static_cast<std::uint32_t>(seconds);
            Log::warn("SFTP cannot carry the modification time of '{}'", operation.source.value());
            return std::nullopt;
        }
    }

    CopyChannel::CopyChannel(
        ssh_session session,
        RemoteIo::ProcessingStrand& strand,
        std::chrono::microseconds callTimeout,
        NativeChannel channel
    )
        : session_{session}
        , strand_{strand}
        , callTimeout_{std::min<std::chrono::microseconds>(callTimeout, std::chrono::hours{1})}
        , channel_{std::move(channel)}
    {}

    CopyChannel::~CopyChannel()
    {
        assert(ended() && "The channel is closed on the processing thread, not by whoever drops it last");
    }

    std::expected<std::shared_ptr<CopyChannel>, CopyChannel::Error>
    CopyChannel::open(ssh_session session, RemoteIo::ProcessingStrand& strand, std::chrono::microseconds callTimeout)
    {
        assert(strand.withinProcessingThread());
        NativeChannel native{ssh_channel_new(session), &ssh_channel_free};
        if (!native)
            return std::unexpected(
                toRemoteError(SftpError{.message = ssh_get_error(session), .sshError = ssh_get_error_code(session)})
            );
        std::shared_ptr<CopyChannel> channel{new CopyChannel{session, strand, callTimeout, std::move(native)}};
        const auto [pushed, id] = strand.pushPermanentTask(
            std::function<TaskStatus()>{
                [weak = std::weak_ptr{channel}]()
                {
                    const auto self = weak.lock();
                    return self ? self->turn() : TaskStatus::Done;
                }
            }
        );
        if (!pushed)
        {
            const auto refused = toRemoteError(
                SftpError{
                    .message = "The task that copies on the server was refused",
                    .wrapperError = WrapperErrors::TaskPushFailed,
                }
            );
            channel->end(refused);
            return std::unexpected(refused);
        }
        return channel;
    }

    void CopyChannel::copy(RemoteIo::CopyFile operation, std::shared_ptr<RemoteIo::AsyncTransferContext> context)
    {
        assert(strand_.withinProcessingThread() && !ended());
        waiting_.push_back(Copy{.operation = std::move(operation), .context = std::move(context)});
        strand_.wake();
    }

    void CopyChannel::end(Error const& reason)
    {
        if (ended())
            return;
        stage_ = Stage::Ended;
        ssh_remove_channel_callbacks(channel_.get(), &callbacks_);
        {
            const WithoutWaiting guard{session_};
            channel_.reset();
        }
        unanswered_.clear();
        // Failing a copy tells its observer, who may come back here.
        const auto copies = std::exchange(copies_, {});
        const auto waiting = std::exchange(waiting_, {});
        for (auto const& copy : copies)
        {
            if (copy.createdDestination)
                Log::warn("'{}' may be left behind incomplete on the server", copy.operation.destination.value());
            copy.context->fail(reason);
        }
        for (auto const& copy : waiting)
            copy.context->fail(reason);
    }

    int CopyChannel::onData(ssh_session, ssh_channel, void* data, uint32_t length, int isStderr, void* self) noexcept
    {
        auto* const channel = static_cast<CopyChannel*>(self);
        if (isStderr == 0)
            channel->answers_.append(std::string_view{static_cast<char const*>(data), length});
        // Another task may have read the socket after the turn of this one.
        channel->strand_.wake();
        return static_cast<int>(length);
    }

    void CopyChannel::onEnd(ssh_session, ssh_channel, void* self) noexcept
    {
        static_cast<CopyChannel*>(self)->strand_.wake();
    }

    std::chrono::microseconds CopyChannel::patience() const
    {
        return stage_ == Stage::Open ? 10 * callTimeout_ : callTimeout_;
    }

    CopyChannel::Error CopyChannel::endedError(std::string message) const
    {
        const bool sessionGoesOn = ssh_is_connected(session_) != 0;
        return RemoteIo::RemoteError{
            .kind =
                sessionGoesOn ? RemoteIo::RemoteErrorKind::Failure : RemoteIo::RemoteErrorKind::ConnectionLost,
            .protocol = RemoteIo::Protocol::Sftp,
            .message = std::move(message),
        };
    }

    std::expected<void, CopyChannel::Error> CopyChannel::openFurther()
    {
        const WithoutWaiting guard{session_};
        const auto refusedError = [this]()
        {
            auto error = endedError(
                fmt::format("The server refused the second SFTP channel that copies files: {}", ssh_get_error(session_))
            );
            if (error.kind != RemoteIo::RemoteErrorKind::ConnectionLost)
                error.kind = RemoteIo::RemoteErrorKind::ConnectionLimit;
            return error;
        };

        if (stage_ == Stage::OpeningChannel)
        {
            const auto result = ssh_channel_open_session(channel_.get());
            if (result == SSH_AGAIN)
                return {};
            if (result != SSH_OK)
                return std::unexpected(refusedError());
            callbacks_.userdata = this;
            callbacks_.channel_data_function = &CopyChannel::onData;
            callbacks_.channel_eof_function = &CopyChannel::onEnd;
            callbacks_.channel_close_function = &CopyChannel::onEnd;
            ssh_callbacks_init(&callbacks_);
            if (ssh_set_channel_callbacks(channel_.get(), &callbacks_) != SSH_OK)
                return std::unexpected(endedError(ssh_get_error(session_)));
            stage_ = Stage::RequestingSubsystem;
        }
        if (stage_ == Stage::RequestingSubsystem)
        {
            const auto result = ssh_channel_request_sftp(channel_.get());
            if (result == SSH_AGAIN)
                return {};
            if (result != SSH_OK)
                return std::unexpected(refusedError());
            requests_.initialize();
            stage_ = Stage::AwaitingVersion;
        }
        return {};
    }

    CopyChannel::TaskStatus CopyChannel::turn()
    {
        if (ended())
            return TaskStatus::Done;

        const auto proceeded = openFurther()
                                   .and_then(
                                       [this]()
                                       {
                                           return takeAnswers();
                                       }
                                   )
                                   .and_then(
                                       [this]()
                                       {
                                           advanceCopies();
                                           // An observer of a copy that ended may have closed the session.
                                           return ended() ? std::expected<void, Error>{} : send();
                                       }
                                   );
        if (!proceeded)
        {
            Log::error("The channel that copies files on the server ends: {}", proceeded.error().toString());
            end(proceeded.error());
        }
        if (ended())
            return TaskStatus::Done;

        if (stage_ != Stage::Open || !unanswered_.empty())
        {
            const auto givesUpAt = lastSignOfLife_ + patience();
            if (Clock::now() >= givesUpAt)
            {
                Log::error("The channel that copies files on the server ends, it does not answer");
                end(
                    RemoteIo::RemoteError{
                        .kind = RemoteIo::RemoteErrorKind::TimedOut,
                        .protocol = RemoteIo::Protocol::Sftp,
                        .message = "The server stopped answering while it copied files",
                    }
                );
                return TaskStatus::Done;
            }
            strand_.wakeAt(givesUpAt);
        }
        // libssh tells of neither the steps of the opening nor of room for more data.
        const bool polls =
            stage_ == Stage::OpeningChannel || stage_ == Stage::RequestingSubsystem || !requests_.unsent().empty();
        return polls ? TaskStatus::Poll : TaskStatus::AwaitInput;
    }

    std::expected<void, CopyChannel::Error> CopyChannel::takeAnswers()
    {
        if (stage_ != Stage::AwaitingVersion && stage_ != Stage::Open)
            return {};
        // Reads the socket without waiting, the data reaches onData().
        const bool over = ssh_channel_poll_timeout(channel_.get(), 0, 0) < 0;
        std::expected<void, Error> usable{};
        auto answer = answers_.next();
        while (usable && answer && *answer)
        {
            usable = takeAnswer(**answer);
            answer = answers_.next();
        }
        if (!usable)
            return usable;
        if (!answer)
            return std::unexpected(protocolViolation(std::move(answer).error()));
        if (over)
            return std::unexpected(endedError("The server closed the SFTP channel that copies files"));
        return {};
    }

    std::expected<void, CopyChannel::Error> CopyChannel::takeAnswer(SftpAnswer const& answer)
    {
        auto const* const version = std::get_if<SftpVersionAnswer>(&answer);
        if ((version != nullptr) != (stage_ == Stage::AwaitingVersion))
            return std::unexpected(protocolViolation("The server sent an SFTP message out of turn"));
        if (version != nullptr)
        {
            if (version->version != sftpProtocolVersion)
                return std::unexpected(
                    protocolViolation(fmt::format("The server speaks SFTP version {}", version->version))
                );
            stage_ = Stage::Open;
            lastSignOfLife_ = Clock::now();
            return {};
        }

        const auto id = std::visit(
            [](auto const& concrete) -> std::uint32_t
            {
                if constexpr (requires { concrete.id; })
                    return concrete.id;
                else
                    return 0u;
            },
            answer
        );
        const auto asked = unanswered_.extract(id);
        if (asked.empty())
            return std::unexpected(protocolViolation(fmt::format("The server answered request {}, which is none", id)));
        auto& copy = *asked.mapped().copy;
        --copy.unanswered;
        const auto taken = takeAnswer(copy, asked.mapped().purpose, answer);
        // After the answer, which looks at how long it took.
        lastSignOfLife_ = Clock::now();
        return taken;
    }

    std::expected<void, CopyChannel::Error>
    CopyChannel::takeAnswer(Copy& copy, Purpose purpose, SftpAnswer const& answer)
    {
        auto const& source = copy.operation.source;
        auto const& destination = copy.operation.destination;
        auto const* const status = std::get_if<SftpStatusAnswer>(&answer);
        const auto fail = [&copy](Error error)
        {
            if (!copy.failure)
                copy.failure = std::move(error);
        };
        const auto unfitting = std::unexpected(protocolViolation("The server answered with the wrong SFTP message"));
        // Answers a request for data with a failure, a success without the data is none.
        const auto failWithStatus = [&](Paths::RemotePath const& path) -> std::expected<void, Error>
        {
            if (status == nullptr || status->code == SSH_FX_OK)
                return unfitting;
            fail(errorOfStatus(*status, path));
            return {};
        };
        const auto succeeded = [&status]()
        {
            return status->code == SSH_FX_OK;
        };

        switch (purpose)
        {
            case Purpose::StatSource:
            {
                auto const* const attributes = std::get_if<SftpAttributesAnswer>(&answer);
                if (attributes == nullptr)
                    return failWithStatus(source);
                if (attributes->mode && (*attributes->mode & modeTypeMask) != 0u &&
                    (*attributes->mode & modeTypeMask) != modeRegularFile)
                    fail(toRemoteError(
                        SftpError{
                            .message = fmt::format("'{}' is not a regular file", source.value()),
                            .sftpError = SSH_FX_FAILURE,
                        }
                    ));
                else if (!attributes->size)
                    fail(toRemoteError(
                        SftpError{
                            .message = fmt::format("The server does not tell the size of '{}'", source.value()),
                            .sftpError = SSH_FX_FAILURE,
                        }
                    ));
                else
                    copy.size = *attributes->size;
                return {};
            }
            case Purpose::OpenSource:
            {
                auto const* const opened = std::get_if<SftpHandleAnswer>(&answer);
                if (opened == nullptr)
                    return failWithStatus(source);
                copy.source = opened->handle;
                return {};
            }
            case Purpose::OpenDestination:
            {
                auto const* const opened = std::get_if<SftpHandleAnswer>(&answer);
                if (opened == nullptr)
                    return failWithStatus(destination);
                copy.destination = opened->handle;
                copy.createdDestination = true;
                return {};
            }
            case Purpose::StatDestination:
            {
                auto const* const attributes = std::get_if<SftpAttributesAnswer>(&answer);
                if (attributes == nullptr)
                    return failWithStatus(destination);
                if (attributes->size != copy.size)
                    fail(truncatedError(
                        fmt::format(
                            "'{}' has {} bytes instead of {}",
                            destination.value(),
                            attributes->size.value_or(0u),
                            copy.size
                        )
                    ));
                return {};
            }
            default:
                break;
        }

        if (status == nullptr)
            return unfitting;
        switch (purpose)
        {
            case Purpose::CopyPiece:
            {
                const auto piece = std::exchange(copy.pieceInFlight, 0u);
                if (status->code == SSH_FX_EOF)
                    fail(truncatedError(fmt::format("'{}' became shorter while it was copied", source.value())));
                else if (!succeeded())
                    fail(errorOfStatus(*status, source));
                else
                {
                    // The server works through its requests one by one, so this one began after its last answer.
                    pieceLength_.record(piece, Clock::now() - lastSignOfLife_);
                    copy.copied += piece;
                    copy.context->addBytesTransferred(
                        static_cast<RemoteIo::AsyncTransferContext::SignedSizeType>(piece)
                    );
                    copy.context->calculateBytesPerSecond();
                    copy.context->reportProgress();
                }
                return {};
            }
            case Purpose::CloseDestination:
                // Where the server reports what it could not write until then.
                if (!succeeded())
                    fail(errorOfStatus(*status, destination));
                return {};
            case Purpose::SetAttributes:
                if (!succeeded())
                    Log::warn(
                        "Failed to set the permissions or the time of a copy: {}",
                        errorOfStatus(*status, destination).message
                    );
                return {};
            case Purpose::RemoveDestination:
                if (!succeeded())
                    Log::warn("Failed to remove an unfinished copy: {}", errorOfStatus(*status, destination).message);
                return {};
            default:
                return {};
        }
    }

    std::uint32_t CopyChannel::request(Copy& copy, Purpose purpose)
    {
        if (unanswered_.empty())
            lastSignOfLife_ = Clock::now();
        ++copy.unanswered;
        ++lastRequestId_;
        unanswered_.insert_or_assign(lastRequestId_, Request{.copy = &copy, .purpose = purpose});
        return lastRequestId_;
    }

    void CopyChannel::startWaitingCopies()
    {
        std::erase_if(
            waiting_,
            [](Copy const& copy)
            {
                return copy.context->hasEnded();
            }
        );
        // A paused copy keeps no other from its turn.
        const auto isPaused = [](Copy const& copy)
        {
            return copy.context->paused();
        };
        auto running = static_cast<std::size_t>(std::ranges::count_if(
            copies_,
            [&isPaused](Copy const& copy)
            {
                return copy.unanswered != 0u || !isPaused(copy);
            }
        ));
        for (auto next = waiting_.begin(); running < maximumCopiesAtOnce && next != waiting_.end();)
        {
            next = std::ranges::find_if_not(next, waiting_.end(), isPaused);
            if (next == waiting_.end())
                break;
            copies_.push_back(std::move(*next));
            next = waiting_.erase(next);
            start(copies_.back());
            ++running;
        }
    }

    void CopyChannel::start(Copy& copy)
    {
        requests_.stat(request(copy, Purpose::StatSource), copy.operation.source);
        requests_.openToRead(request(copy, Purpose::OpenSource), copy.operation.source);
        requests_.createToWrite(
            request(copy, Purpose::OpenDestination), copy.operation.destination, permissionsWhileCopying
        );
    }

    void CopyChannel::advanceCopies()
    {
        if (stage_ != Stage::Open)
            return;
        startWaitingCopies();
        Copies done{};
        for (auto copy = copies_.begin(); copy != copies_.end();)
        {
            const auto current = copy++;
            if (current->unanswered == 0u && advance(*current))
                done.splice(done.end(), copies_, current);
        }
        // Tells the observers, who may close the session or start another copy.
        for (auto copy = done.begin(); copy != done.end();)
        {
            const auto current = copy++;
            if (current->failure)
                current->context->fail(*current->failure);
            else
                current->context->complete();
            // Canceled at the last moment, the next turn removes the file.
            if (current->createdDestination && current->context->outcome() != RemoteIo::AsyncTransferContext::Outcome::Completed)
                copies_.splice(copies_.end(), done, current);
        }
    }

    bool CopyChannel::advance(Copy& copy)
    {
        if (copy.failure || copy.context->hasEnded())
            return abandon(copy);
        if (copy.finishing)
            return true;
        if (copy.context->paused())
        {
            copy.context->restartRateSample();
            return false;
        }
        if (copy.copied < copy.size)
            sendNextPiece(copy);
        if (copy.copied + copy.pieceInFlight == copy.size)
            sendFinish(copy);
        return false;
    }

    void CopyChannel::sendNextPiece(Copy& copy)
    {
        copy.pieceInFlight = std::min(pieceLength_.bytes(), copy.size - copy.copied);
        requests_.copyData(
            request(copy, Purpose::CopyPiece), *copy.source, *copy.destination, copy.copied, copy.pieceInFlight
        );
    }

    void CopyChannel::sendFinish(Copy& copy)
    {
        copy.finishing = true;
        const auto source = std::exchange(copy.source, std::nullopt);
        const auto destination = std::exchange(copy.destination, std::nullopt);
        requests_.statHandle(request(copy, Purpose::StatDestination), *destination);
        requests_.setAttributes(
            request(copy, Purpose::SetAttributes),
            *destination,
            copy.operation.permissions,
            sftpTimeOf(copy.operation)
        );
        requests_.closeHandle(request(copy, Purpose::CloseDestination), *destination);
        requests_.closeHandle(request(copy, Purpose::CloseSource), *source);
    }

    bool CopyChannel::abandon(Copy& copy)
    {
        if (const auto source = std::exchange(copy.source, std::nullopt))
            requests_.closeHandle(request(copy, Purpose::CloseSource), *source);
        if (const auto destination = std::exchange(copy.destination, std::nullopt))
            requests_.closeHandle(request(copy, Purpose::CloseDestination), *destination);
        if (std::exchange(copy.createdDestination, false))
            requests_.remove(request(copy, Purpose::RemoveDestination), copy.operation.destination);
        return copy.unanswered == 0u;
    }

    std::expected<void, CopyChannel::Error> CopyChannel::send()
    {
        if (requests_.unsent().empty())
            return {};
        const WithoutWaiting guard{session_};
        // In one call: the server delays its answer to the second of two small writes.
        const auto sent = ssh_channel_write(
            channel_.get(), requests_.unsent().data(), static_cast<std::uint32_t>(requests_.unsent().size())
        );
        if (sent < 0)
            return std::unexpected(
                endedError(fmt::format("The channel that copies files failed: {}", ssh_get_error(session_)))
            );
        requests_.markSent(static_cast<std::size_t>(sent));
        return {};
    }
}
