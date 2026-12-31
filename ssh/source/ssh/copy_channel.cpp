#include <ssh/copy_channel.hpp>
#include <ssh/sftp_error_conversion.hpp>
#include <log/log.hpp>

#include <libssh/sftp.h>

#include <fmt/format.h>

#include <algorithm>
#include <cassert>
#include <iterator>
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
        constexpr std::uint32_t modeDirectory = 0040000u;

        /**
         * @brief Whether a piece keeps the server busy for a time that counts. The others go at once.
         */
        constexpr bool isLarge(std::uint64_t piece)
        {
            return piece >= CopyPieceLength::smallest;
        }

        /** @brief How often to look whether a channel opened that no copy waits for. */
        constexpr auto unhurriedPoll = std::chrono::milliseconds{250};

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

        RemoteIo::RemoteError unfittingAnswer()
        {
            return protocolViolation("The server answered with the wrong SFTP message");
        }

        RemoteIo::RemoteError failureError(std::string message)
        {
            return toRemoteError(SftpError{.message = std::move(message), .sftpError = SSH_FX_FAILURE});
        }

        RemoteIo::RemoteError alreadyExistsError(Paths::RemotePath const& path)
        {
            return RemoteIo::RemoteError{
                .kind = RemoteIo::RemoteErrorKind::AlreadyExists,
                .protocol = RemoteIo::Protocol::Sftp,
                .message = fmt::format("'{}' already exists", path.value()),
            };
        }

        /**
         * @brief Whether the attributes are those of a regular file, as far as the server tells the type.
         */
        bool isRegularFile(SftpAttributesAnswer const& attributes)
        {
            const auto type = attributes.mode.value_or(0u) & modeTypeMask;
            return type == 0u || type == modeRegularFile;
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
        std::optional<std::uint32_t> sftpTimeOf(RemoteIo::CopyRemoteFile const& operation)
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

    void CopyChannel::copy(RemoteIo::CopyRemoteFile operation, std::shared_ptr<RemoteIo::CopyContext> context)
    {
        assert(strand_.withinProcessingThread() && !ended());
        if (!awaitsServer())
            lastSignOfLife_ = Clock::now();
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
            // Freeing closes an open channel, but not when the socket is full. It is, if at all, for the first message.
            if (ssh_channel_is_open(channel_.get()) != 0)
                ssh_channel_send_eof(channel_.get());
            channel_.reset();
        }
        for (auto const& [id, request] : std::exchange(unanswered_, {}))
        {
            if (request.purpose == Purpose::OpenDestination || request.purpose == Purpose::RemoveDestination)
                request.copy->createdDestination = true;
        }
        // Ending a copy tells its observer, who may come back here.
        const auto copies = std::exchange(copies_, {});
        for (auto const& copy : copies)
        {
            if (isDone(copy))
                copy.context->complete();
            else
                copy.context->fail(copy.failure.value_or(reason));
            settleWithoutCleanup(copy);
        }
        failWaitingCopies(reason);
    }

    void CopyChannel::settleWithoutCleanup(Copy const& copy)
    {
        if (copy.createdDestination && copy.context->outcome() != Outcome::Completed)
        {
            Log::warn("'{}' may be left behind on the server", copy.operation.destination.value());
            copy.context->leaveBehind();
        }
        copy.context->settle();
    }

    void CopyChannel::failWaitingCopies(Error const& reason)
    {
        const auto waiting = std::exchange(waiting_, {});
        for (auto const& copy : waiting)
        {
            copy.context->fail(reason);
            copy.context->settle();
        }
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
            const bool asks = !std::exchange(askedToOpen_, true);
            const auto result = ssh_channel_open_session(channel_.get());
            // The server gets its time from the request on, however late this turn is.
            if (asks || result == SSH_OK)
                lastSignOfLife_ = Clock::now();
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
            lastSignOfLife_ = Clock::now();
        }
        return {};
    }

    CopyChannel::TaskStatus CopyChannel::turn()
    {
        dropCanceledCopies();
        if (ended())
            return TaskStatus::Done;

        const auto proceeded = openFurther()
                                   .and_then(
                                       [this]()
                                       {
                                           return readAnswers();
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
            // The copies tell the user.
            Log::error(
                Log::Toast::Skip,
                "The channel that copies files on the server ends: {}",
                proceeded.error().toString()
            );
            end(proceeded.error());
        }
        if (!ended())
            giveUpWhenOverdue();
        if (ended())
            return TaskStatus::Done;

        // libssh tells of neither the steps of the opening nor of room for more data.
        const bool opens = stage_ == Stage::OpeningChannel || stage_ == Stage::RequestingSubsystem;
        if ((opens && awaitsServer()) || !requests_.unsent().empty())
            return TaskStatus::Poll;
        if (awaitsServer())
            strand_.wakeAt(lastSignOfLife_ + patience());
        else if (opens)
            strand_.wakeAt(Clock::now() + unhurriedPoll);
        return TaskStatus::AwaitInput;
    }

    bool CopyChannel::awaitsServer() const
    {
        // Nobody needs a channel that opens after its copies were given up.
        if (stage_ == Stage::OpeningChannel)
            return !waiting_.empty();
        return stage_ != Stage::Open || !unanswered_.empty();
    }

    void CopyChannel::giveUpWhenOverdue()
    {
        if (!awaitsServer() || Clock::now() < lastSignOfLife_ + patience())
            return;
        auto error = RemoteIo::RemoteError{
            .kind = RemoteIo::RemoteErrorKind::TimedOut,
            .protocol = RemoteIo::Protocol::Sftp,
            .message = "The server stopped answering while it copied files",
        };
        if (stage_ != Stage::Open)
            error.message = "The server did not open the second SFTP channel that copies files in time";
        Log::error(Log::Toast::Skip, "{}", error.message);
        if (stage_ == Stage::OpeningChannel)
            failWaitingCopies(error);
        else
            end(error);
    }

    std::expected<void, CopyChannel::Error> CopyChannel::readAnswers()
    {
        if (stage_ != Stage::AwaitingVersion && stage_ != Stage::Open)
            return {};
        // Reads the socket without waiting, the data reaches onData().
        const bool over = ssh_channel_poll_timeout(channel_.get(), 0, 0) < 0;
        std::expected<void, Error> usable{};
        auto answer = answers_.next();
        while (usable && !ended() && answer && *answer)
        {
            usable = assignAnswer(**answer);
            answer = answers_.next();
        }
        // An observer that hears of a piece may have closed the session.
        if (!usable || ended())
            return usable;
        if (!answer)
            return std::unexpected(protocolViolation(std::move(answer).error()));
        if (over)
            return std::unexpected(endedError("The server closed the SFTP channel that copies files"));
        return {};
    }

    std::expected<void, CopyChannel::Error> CopyChannel::assignAnswer(SftpAnswer const& answer)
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
        const auto taken = applyAnswer(copy, asked.mapped().purpose, answer);
        // After the answer, which looks at how long it took.
        lastSignOfLife_ = Clock::now();
        return taken;
    }

    std::expected<void, CopyChannel::Error>
    CopyChannel::applyAnswer(Copy& copy, Purpose purpose, SftpAnswer const& answer)
    {
        switch (purpose)
        {
            case Purpose::StatSource:
            case Purpose::OpenSource:
            case Purpose::OpenDestination:
            case Purpose::LookUpDestination:
            case Purpose::LookUpFinalPlace:
            case Purpose::StatDestination:
                return applyData(copy, purpose, answer);
            case Purpose::CopyPiece:
            case Purpose::SetAttributes:
            case Purpose::CloseSource:
            case Purpose::CloseDestination:
            case Purpose::Move:
            case Purpose::RemoveDestination:
                break;
        }
        auto const* const status = std::get_if<SftpStatusAnswer>(&answer);
        if (status == nullptr)
            return std::unexpected(unfittingAnswer());
        applyStatus(copy, purpose, *status);
        return {};
    }

    std::expected<void, CopyChannel::Error>
    CopyChannel::applyData(Copy& copy, Purpose purpose, SftpAnswer const& answer)
    {
        auto const& source = copy.operation.source;
        auto const& destination = copy.operation.destination;

        if (auto const* const status = std::get_if<SftpStatusAnswer>(&answer))
        {
            // Success without the data is no answer.
            if (status->code == SSH_FX_OK)
                return std::unexpected(unfittingAnswer());
            // Nothing is there, so the failure of the open or the move stands.
            if (purpose == Purpose::LookUpDestination || purpose == Purpose::LookUpFinalPlace)
                return {};
            const bool concernsSource = purpose == Purpose::StatSource || purpose == Purpose::OpenSource;
            // Servers refuse a taken name with a general failure.
            if (purpose == Purpose::OpenDestination && !copy.failure && status->code == SSH_FX_FAILURE)
                requests_.lstat(request(copy, Purpose::LookUpDestination), destination);
            copy.failWith(errorOfStatus(*status, concernsSource ? source : destination));
            return {};
        }

        if (purpose == Purpose::OpenSource || purpose == Purpose::OpenDestination)
        {
            auto const* const opened = std::get_if<SftpHandleAnswer>(&answer);
            if (opened == nullptr)
                return std::unexpected(unfittingAnswer());
            (purpose == Purpose::OpenSource ? copy.source : copy.destination) = opened->handle;
            copy.createdDestination = copy.createdDestination || purpose == Purpose::OpenDestination;
            return {};
        }

        auto const* const attributes = std::get_if<SftpAttributesAnswer>(&answer);
        if (attributes == nullptr)
            return std::unexpected(unfittingAnswer());
        if (purpose == Purpose::LookUpDestination)
            copy.failure = alreadyExistsError(destination);
        else if (purpose == Purpose::LookUpFinalPlace)
        {
            // Before the copy, before its move, or after the server refused that: then it says more than the refusal.
            if (auto refusal = refusalOfPlace(copy, *attributes))
                copy.failure = std::move(refusal);
        }
        else if (purpose == Purpose::StatDestination && attributes->size != copy.size)
            copy.failWith(truncatedError(
                fmt::format(
                    "'{}' has {} bytes instead of {}", destination.value(), attributes->size.value_or(0u), copy.size
                )
            ));
        else if (purpose == Purpose::StatSource && !isRegularFile(*attributes))
            copy.failWith(failureError(fmt::format("'{}' is not a regular file", source.value())));
        else if (purpose == Purpose::StatSource && !attributes->size)
            copy.failWith(failureError(fmt::format("The server does not tell the size of '{}'", source.value())));
        else if (purpose == Purpose::StatSource)
            copy.size = *attributes->size;
        return {};
    }

    void CopyChannel::applyStatus(Copy& copy, Purpose purpose, SftpStatusAnswer const& status)
    {
        if (purpose == Purpose::CopyPiece)
            return applyPiece(copy, status);
        if (purpose == Purpose::Move)
            return applyMove(copy, status);
        if (status.code == SSH_FX_OK)
            return;
        const auto error = errorOfStatus(status, copy.operation.destination);
        // Where the server reports what it could not write until then.
        if (purpose == Purpose::CloseDestination)
            copy.failWith(error);
        else if (purpose == Purpose::SetAttributes)
            Log::warn("Failed to set the permissions or the time of a copy: {}", error.message);
        else if (purpose == Purpose::RemoveDestination)
            Log::warn("Failed to remove an unfinished copy: {}", error.message);
    }

    void CopyChannel::applyMove(Copy& copy, SftpStatusAnswer const& status)
    {
        auto const& finalPlace = copy.operation.finalPlace->path;
        if (status.code == SSH_FX_OK)
        {
            copy.createdDestination = false;
            copy.context->arrive();
            return;
        }
        copy.failWith(errorOfStatus(status, finalPlace));
        // Servers refuse a taken name with a general failure.
        if (status.code == SSH_FX_FAILURE)
            requests_.lstat(request(copy, Purpose::LookUpFinalPlace), finalPlace);
    }

    std::optional<CopyChannel::Error>
    CopyChannel::refusalOfPlace(Copy const& copy, SftpAttributesAnswer const& existing)
    {
        auto const& finalPlace = *copy.operation.finalPlace;
        if (!finalPlace.mayReplace)
            return alreadyExistsError(finalPlace.path);
        if ((existing.mode.value_or(0u) & modeTypeMask) == modeDirectory)
            return failureError(fmt::format("'{}' is a directory", finalPlace.path.value()));
        return std::nullopt;
    }

    void CopyChannel::applyPiece(Copy& copy, SftpStatusAnswer const& status)
    {
        const auto piece = std::exchange(copy.pieceInFlight, 0u);
        if (isLarge(piece))
            bytesInFlight_ -= piece;
        if (status.code == SSH_FX_EOF)
            return copy.failWith(
                truncatedError(fmt::format("'{}' became shorter while it was copied", copy.operation.source.value()))
            );
        if (status.code != SSH_FX_OK)
            return copy.failWith(errorOfStatus(status, copy.operation.source));

        // The server works through its requests one by one, so this one began after its last answer.
        pieceLength_.record(piece, Clock::now() - lastSignOfLife_);
        copy.copied += piece;
        // An observer that closes the session ends the copy while it is told.
        const auto context = copy.context;
        context->addBytesTransferred(static_cast<RemoteIo::AsyncTransferContext::SignedSizeType>(piece));
        context->calculateBytesPerSecond();
        context->reportProgress();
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

    void CopyChannel::dropCanceledCopies()
    {
        const auto canceled = std::ranges::stable_partition(
            waiting_,
            [](Copy const& copy)
            {
                return !copy.context->hasEnded();
            }
        );
        const std::vector<Copy> dropped{
            std::make_move_iterator(canceled.begin()), std::make_move_iterator(canceled.end())
        };
        waiting_.erase(canceled.begin(), canceled.end());
        for (auto const& copy : dropped)
            copy.context->settle();
    }

    void CopyChannel::startWaitingCopies()
    {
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
        const auto isDue = [this, &isPaused](Copy const& copy)
        {
            return !isPaused(copy) && !isBeingCleanedUp(copy.operation.destination);
        };
        auto next = std::ranges::find_if(waiting_, isDue);
        while (running < maximumCopiesAtOnce && next != waiting_.end())
        {
            const bool isTaken = isBeingWritten(next->operation.destination);
            auto& copy = copies_.emplace_back(std::move(*next));
            next = std::ranges::find_if(waiting_.erase(next), waiting_.end(), isDue);
            ++running;
            if (!isTaken)
            {
                start(copy);
                continue;
            }
            copy.failWith(alreadyExistsError(copy.operation.destination));
            strand_.wake();
        }
    }

    bool CopyChannel::isBeingCleanedUp(Paths::RemotePath const& destination) const
    {
        return std::ranges::any_of(
            copies_,
            [&destination](Copy const& copy)
            {
                return copy.operation.destination == destination && (copy.failure || copy.context->hasEnded());
            }
        );
    }

    bool CopyChannel::isBeingWritten(Paths::RemotePath const& destination) const
    {
        return std::ranges::any_of(
            copies_,
            [&destination](Copy const& copy)
            {
                return copy.operation.destination == destination;
            }
        );
    }

    void CopyChannel::start(Copy& copy)
    {
        copy.context->begin();
        if (auto const& finalPlace = copy.operation.finalPlace)
            requests_.lstat(request(copy, Purpose::LookUpFinalPlace), finalPlace->path);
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
        Copies done{};
        largePieceRefused_ = false;
        for (auto copy = copies_.begin(); copy != copies_.end();)
        {
            const auto current = copy++;
            if (current->unanswered != 0u)
                continue;
            if (advance(*current))
                done.splice(done.end(), copies_, current);
            // To the end, so that the copies take turns. It is met there again, but waits for an answer now.
            else if (current->pieceInFlight != 0u)
                copies_.splice(copies_.end(), copies_, current);
        }
        // Tells the observers, who may close the session or start another copy.
        for (auto copy = done.begin(); copy != done.end();)
        {
            const auto current = copy++;
            if (current->failure)
                current->context->fail(*current->failure);
            else
                current->context->complete();
            // Canceled at the last moment, the next turn removes the file. An ended channel has none.
            if (!ended() && current->createdDestination && current->context->outcome() != Outcome::Completed)
                copies_.splice(copies_.end(), done, current);
            else
                settleWithoutCleanup(*current);
        }
        // Last, so that a copy may go where one that is done with its cleanup was. Nothing starts on an ended channel.
        if (!ended())
            startWaitingCopies();
    }

    bool CopyChannel::isDone(Copy const& copy)
    {
        if (copy.operation.finalPlace)
            return copy.context->arrived();
        return copy.finishing && copy.unanswered == 0u && !copy.failure;
    }

    bool CopyChannel::advance(Copy& copy)
    {
        if (copy.failure || copy.context->hasEnded())
            return abandon(copy);
        if (isDone(copy))
            return true;
        if (copy.finishing)
        {
            sendMove(copy);
            return false;
        }
        if (copy.context->paused())
        {
            copy.context->restartRateSample();
            return false;
        }
        if (copy.copied < copy.size && !sendNextPiece(copy))
            return false;
        if (copy.copied + copy.pieceInFlight == copy.size)
            sendFinish(copy);
        return false;
    }

    bool CopyChannel::sendNextPiece(Copy& copy)
    {
        const auto piece = std::min(pieceLength_.bytes(), copy.size - copy.copied);
        if (isLarge(piece))
        {
            const bool fits = bytesInFlight_ == 0u || bytesInFlight_ + piece <= piecesAtOnce * pieceLength_.bytes();
            // The first that does not fit gets the next gap, else shorter ones would fill every gap before it.
            largePieceRefused_ = largePieceRefused_ || !fits;
            if (largePieceRefused_)
                return false;
            bytesInFlight_ += piece;
        }
        copy.pieceInFlight = piece;
        requests_.copyData(
            request(copy, Purpose::CopyPiece), *copy.source, *copy.destination, copy.copied, copy.pieceInFlight
        );
        return true;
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
        // Again, the copy may have taken long and not every server refuses to rename to a taken name.
        if (auto const& finalPlace = copy.operation.finalPlace; finalPlace && !finalPlace->mayReplace)
            requests_.lstat(request(copy, Purpose::LookUpFinalPlace), finalPlace->path);
    }

    void CopyChannel::sendMove(Copy& copy)
    {
        auto const& [path, mayReplace] = *copy.operation.finalPlace;
        const auto id = request(copy, Purpose::Move);
        if (mayReplace)
            requests_.renameReplacing(id, copy.operation.destination, path);
        else
            requests_.rename(id, copy.operation.destination, path);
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
