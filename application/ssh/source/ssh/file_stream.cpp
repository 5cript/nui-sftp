#include <ssh/file_stream.hpp>
#include <ssh/sftp_error_conversion.hpp>
#include <ssh/sftp_session.hpp>
#include <ssh/async/request_window.hpp>
#include <remote_io/transfer_rate_limiter.hpp>

#include <algorithm>
#include <cassert>
#include <deque>
#include <functional>
#include <optional>
#include <utility>
#include <vector>
#include <chrono>

namespace SecureShell
{
    namespace
    {
        using TaskStatus = RemoteIo::ProcessingThread::PermanentTaskStatus;

        /** @brief Bytes a transfer moves per turn at least; several turns make up a cycle. */
        constexpr IFileStream::SignedSizeType targetBytesPerTurn = 256 * 1024;

        bool turnExpired(std::chrono::steady_clock::time_point turnStart, std::chrono::steady_clock::duration limit)
        {
            return std::chrono::steady_clock::now() - turnStart > limit;
        }

        RemoteIo::RemoteError expiredError(std::string_view what)
        {
            return toRemoteError(
                SftpError{
                    .message = fmt::format("{} expired during the transfer", what),
                    .wrapperError = WrapperErrors::SharedPtrDestroyed,
                }
            );
        }

        RemoteIo::RemoteError closedError()
        {
            return toRemoteError(
                SftpError{
                    .message = "The file was closed during the transfer",
                    .wrapperError = WrapperErrors::FileNull,
                }
            );
        }

        /**
         * @brief The error of @p what, with what libssh said about a lost connection, a timeout for one.
         */
        RemoteIo::RemoteError transferError(SftpSession& sftp, std::string_view what)
        {
            auto error = sftp.lastError();
            error.message = error.kind == RemoteIo::RemoteErrorKind::ConnectionLost && !error.message.empty()
                ? fmt::format("{}: {}", what, error.message)
                : std::string{what};
            return error;
        }

        /**
         * @brief The largest request of a transfer: the buffer size, or the server's limit when that is smaller.
         */
        IFileStream::SignedSizeType largestRequest(IFileStream::SignedSizeType bufferSize, std::size_t serverLimit)
        {
            const auto limit = static_cast<IFileStream::SignedSizeType>(serverLimit);
            return std::max(IFileStream::SignedSizeType{1}, limit > 0 ? std::min(bufferSize, limit) : bufferSize);
        }

        /**
         * @brief A request that was sent but whose answer was not taken yet.
         */
        struct PendingRequest
        {
            std::unique_ptr<sftp_aio_struct, decltype(&sftp_aio_free)> request;
            std::uint64_t offset;
            IFileStream::SignedSizeType length;
        };

        /**
         * @brief What one read request brought.
         */
        struct ReceivedRead
        {
            std::uint64_t offset;
            IFileStream::SignedSizeType requested;
            IFileStream::SignedSizeType received;
        };

        /**
         * @brief The requests one transfer keeps in flight, oldest first.
         *
         * A blocking sftp_read or sftp_write sends one request and waits for its answer, so the link
         * idles for a round trip and the server's processing per call. Keeping a window of requests
         * in flight hides both. Answers to requests nobody waits for would stay queued in the sftp
         * session, so the pipeline is drained before a transfer ends.
         */
        class RequestPipeline
        {
          public:
            using SignedSizeType = IFileStream::SignedSizeType;

            /**
             * @param largestRequest The buffer size or the server limit, no request is larger.
             */
            explicit RequestPipeline(SignedSizeType largestRequest) noexcept
                : window_{largestRequest}
            {}

            bool empty() const noexcept
            {
                return pending_.empty();
            }

            SignedSizeType inFlightBytes() const noexcept
            {
                return inFlightBytes_;
            }

            RequestWindow& window() noexcept
            {
                return window_;
            }

            /**
             * @brief Whether the stream closed the file under the transfer, possibly from the transfer's own callback.
             *        Its requests were discarded then and the file must no longer be used.
             */
            bool fileClosed() const noexcept
            {
                return fileClosed_;
            }

            void markFileClosed() noexcept
            {
                fileClosed_ = true;
            }

          protected:
            void push(sftp_aio request, std::uint64_t offset, SignedSizeType length)
            {
                pending_.push_back(PendingRequest{.request = {request, sftp_aio_free}, .offset = offset, .length = length});
                inFlightBytes_ += length;
            }

            /**
             * @brief Adds a request whose answer is taken before those of all others.
             */
            void pushOldest(sftp_aio request, std::uint64_t offset, SignedSizeType length)
            {
                pending_.push_front(PendingRequest{.request = {request, sftp_aio_free}, .offset = offset, .length = length});
                inFlightBytes_ += length;
            }

            /**
             * @brief The size of the next request: 0 when nothing is left to ask for, the window is full, or the
             *        transfer rate limit permits nothing now.
             *
             * @param left Bytes of the file no request carries yet.
             */
            SignedSizeType permittedRequest(SignedSizeType left, RemoteIo::TransferThrottle& throttle)
            {
                if (left <= 0 || inFlightBytes() >= window().windowBytes())
                    return 0;
                const auto wanted = std::min<SignedSizeType>(left, window().requestBytes());
                return static_cast<SignedSizeType>(
                    throttle.permit(static_cast<std::size_t>(wanted), std::chrono::steady_clock::now())
                );
            }

            PendingRequest popOldest()
            {
                auto oldest = std::move(pending_.front());
                pending_.pop_front();
                inFlightBytes_ -= oldest.length;
                return oldest;
            }

            /**
             * @brief Waits for every request still in flight and throws its answer away.
             *
             * @param canWait False when the file or the session is gone, then the requests are only freed.
             * @param wait Takes the answer of one request of the given length, freeing it.
             */
            template <typename WaitT>
            void discard(bool canWait, WaitT&& wait)
            {
                if (canWait)
                {
                    for (auto& pending : pending_)
                    {
                        auto* request = pending.request.release();
                        std::ignore = wait(&request, pending.length);
                        pending.request.reset(request);
                    }
                }
                pending_.clear();
                inFlightBytes_ = 0;
            }

          private:
            std::deque<PendingRequest> pending_{};
            SignedSizeType inFlightBytes_{0};
            RequestWindow window_;
            bool fileClosed_{false};
        };

        /**
         * @brief The read requests one download keeps in flight.
         */
        class ReadPipeline : public RequestPipeline
        {
          public:
            using RequestPipeline::RequestPipeline;

            /**
             * @brief Sends requests until the window is full, everything is requested, or the transfer rate limit
             *        permits no more.
             *
             * @param unrequested Bytes of the file no request asks for yet.
             * @param throttle The turn of this download at the transfer rate limit.
             */
            std::expected<void, RemoteIo::RemoteError> fill(
                SftpSession& sftp,
                sftp_file file,
                SignedSizeType unrequested,
                RemoteIo::TransferThrottle& throttle
            )
            {
                if (!nextOffset_)
                    nextOffset_ = sftp_tell64(file);
                const auto permitted = [&]()
                {
                    return permittedRequest(unrequested, throttle);
                };
                for (auto length = permitted(); length > 0; length = permitted())
                {
                    auto request = begin(sftp, file, *nextOffset_, length);
                    if (!request)
                        return std::unexpected(std::move(request).error());
                    push(request->first, *nextOffset_, request->second);
                    throttle.moved(static_cast<std::size_t>(request->second));
                    *nextOffset_ += static_cast<std::uint64_t>(request->second);
                    unrequested -= request->second;
                }
                return {};
            }

            /**
             * @brief Asks for the rest of a short answer before the answers of the requests after it.
             */
            std::expected<void, RemoteIo::RemoteError>
            requestGap(SftpSession& sftp, sftp_file file, ReceivedRead const& read)
            {
                const auto offset = read.offset + static_cast<std::uint64_t>(read.received);
                auto request = begin(sftp, file, offset, read.requested - read.received);
                if (!request)
                    return std::unexpected(std::move(request).error());
                pushOldest(request->first, offset, request->second);
                return {};
            }

            /**
             * @brief Waits for the oldest request and copies its data into the buffer.
             */
            std::expected<ReceivedRead, RemoteIo::RemoteError>
            receiveOldest(SftpSession& sftp, char* buffer, SignedSizeType bufferSize)
            {
                auto oldest = popOldest();
                auto* request = oldest.request.release();
                const auto received =
                    sftp.awaitServer(sftp_aio_wait_read, &request, buffer, static_cast<std::size_t>(bufferSize));
                // Frees the request in every case but SSH_AGAIN, which a blocking file does not return.
                oldest.request.reset(request);
                if (received < 0)
                    return std::unexpected(transferError(sftp, "Reading the remote file failed"));
                return ReceivedRead{
                    .offset = oldest.offset,
                    .requested = oldest.length,
                    .received = static_cast<SignedSizeType>(received),
                };
            }

            /**
             * @brief Takes the answers into a buffer of its own, the transfer's may be gone when the stream closes.
             *
             * @param file The open remote file, null when it was closed already.
             */
            void discard(sftp_file file)
            {
                std::vector<char> scratch{};
                RequestPipeline::discard(
                    file != nullptr,
                    [&scratch](sftp_aio* request, SignedSizeType length)
                    {
                        scratch.resize(std::max(scratch.size(), static_cast<std::size_t>(length)));
                        return sftp_aio_wait_read(request, scratch.data(), scratch.size());
                    }
                );
            }

          private:
            /**
             * @brief Sends a read request at @p offset, libssh reads at the file position, which its short answers
             *        move back.
             *
             * @return The request and the bytes it asks for.
             */
            static std::expected<std::pair<sftp_aio, SignedSizeType>, RemoteIo::RemoteError>
            begin(SftpSession& sftp, sftp_file file, std::uint64_t offset, SignedSizeType length)
            {
                sftp_seek64(file, offset);
                sftp_aio request{nullptr};
                const auto sent = sftp_aio_begin_read(file, static_cast<std::size_t>(length), &request);
                if (sent < 0)
                    return std::unexpected(transferError(sftp, "Requesting from the remote file failed"));
                return std::pair{request, static_cast<SignedSizeType>(sent)};
            }

          private:
            /** @brief Where the next request of the file starts, taken from the file on the first fill. */
            std::optional<std::uint64_t> nextOffset_{};
        };

        /**
         * @brief The write requests one upload keeps in flight. libssh copies the data into the
         *        request when sending it, so the buffer is free again right away.
         */
        class WritePipeline : public RequestPipeline
        {
          public:
            using RequestPipeline::RequestPipeline;

            /**
             * @brief Reads local data and sends it until the window is full or everything is sent.
             *
             * @param unsent Bytes of the file no request carries yet.
             * @param doRead Reads up to the given bytes into the buffer, returns how many it read.
             * @param throttle The turn of this upload at the transfer rate limit.
             */
            std::expected<void, RemoteIo::RemoteError> fill(
                SftpSession& sftp,
                sftp_file file,
                SignedSizeType unsent,
                char const* buffer,
                std::function<SignedSizeType(SignedSizeType)> const& doRead,
                RemoteIo::TransferThrottle& throttle
            )
            {
                const auto permitted = [&]()
                {
                    return permittedRequest(unsent, throttle);
                };
                for (auto permittedLength = permitted(); permittedLength > 0; permittedLength = permitted())
                {
                    const auto amountRead = doRead(permittedLength);
                    if (fileClosed())
                        return std::unexpected(closedError());
                    if (amountRead <= 0)
                    {
                        return std::unexpected(toRemoteError(
                            SftpError{
                                .message = "Reading the local file failed",
                                .wrapperError = WrapperErrors::LocalIoFailure,
                            }
                        ));
                    }
                    const auto length = std::min(unsent, amountRead);
                    // libssh caps a request at the server limit, the rest goes in further requests.
                    for (SignedSizeType sentTotal = 0; sentTotal < length;)
                    {
                        const auto offset = sftp_tell64(file);
                        sftp_aio request{nullptr};
                        const auto sent = sftp_aio_begin_write(
                            file, buffer + sentTotal, static_cast<std::size_t>(length - sentTotal), &request
                        );
                        if (sent < 0)
                            return std::unexpected(transferError(sftp, "Writing the remote file failed"));
                        push(request, offset, static_cast<SignedSizeType>(sent));
                        sentTotal += sent;
                    }
                    throttle.moved(static_cast<std::size_t>(length));
                    unsent -= length;
                }
                return {};
            }

            /**
             * @brief Waits until the server wrote the oldest request.
             *
             * @return The bytes it wrote. SFTP writes all of a request or fails.
             */
            std::expected<SignedSizeType, RemoteIo::RemoteError> completeOldest(SftpSession& sftp)
            {
                auto oldest = popOldest();
                auto* request = oldest.request.release();
                const auto written = sftp.awaitServer(sftp_aio_wait_write, &request);
                oldest.request.reset(request);
                if (written < 0)
                    return std::unexpected(transferError(sftp, "Writing the remote file failed"));
                return static_cast<SignedSizeType>(written);
            }

            /**
             * @param file The open remote file, null when it was closed already.
             */
            void discard(sftp_file file)
            {
                RequestPipeline::discard(
                    file != nullptr,
                    [](sftp_aio* request, SignedSizeType)
                    {
                        return sftp_aio_wait_write(request);
                    }
                );
            }
        };

        /**
         * @brief What the task of a transfer answers after a turn that did not end it. With nothing in flight the
         *        transfer rate limit permitted no request: the task rests until its turn.
         */
        TaskStatus afterTurn(
            RequestPipeline const& pipeline,
            RemoteIo::TransferThrottle const& throttle,
            RemoteIo::ProcessingStrand& strand
        )
        {
            if (!pipeline.empty())
                return TaskStatus::Busy;
            strand.wakeAt(throttle.readyAt());
            return TaskStatus::Idle;
        }
    }

#define VERIFY_FILE_STREAM() \
    if (!file_) \
    return std::unexpected(toRemoteError(SftpError{.message = "File is null", .wrapperError = WrapperErrors::FileNull}))

    template <typename FunctionT>
    void FileStream::perform(FunctionT&& func)
    {
        if (auto sftp = sftp_.lock(); sftp)
            sftp->perform(std::forward<FunctionT>(func));
    }

    template <typename FunctionT>
    auto FileStream::performPromise(FunctionT&& func)
    {
        if (auto sftp = sftp_.lock(); sftp)
            return sftp->performPromise(std::forward<FunctionT>(func));

        using ResultType = std::invoke_result_t<std::decay_t<FunctionT>>;
        std::promise<ResultType> promise{};
        promise.set_value(
            std::unexpected(toRemoteError(
                SftpError{
                    .message = "Owner is null",
                    .wrapperError = WrapperErrors::OwnerNull,
                }
            ))
        );
        return promise.get_future();
    }

    template <typename FunctionT, typename... ArgumentTs>
    auto FileStream::awaitServer(FunctionT&& function, ArgumentTs&&... arguments)
    {
        if (auto sftp = sftp_.lock(); sftp)
            return sftp->awaitServer(std::forward<FunctionT>(function), std::forward<ArgumentTs>(arguments)...);
        return std::invoke(std::forward<FunctionT>(function), std::forward<ArgumentTs>(arguments)...);
    }

    sftp_file FileStream::answeringFile() const
    {
        const auto sftp = sftp_.lock();
        return sftp && !sftp->givenUp() ? file_.get() : nullptr;
    }

    FileStream::FileStream(std::shared_ptr<SftpSession> sftp, sftp_file file, sftp_limits_struct limits)
        : sftp_{std::move(sftp)}
        , file_{file, makeFileDeleter()}
        , limits_{limits}
    {}
    FileStream::~FileStream() = default;
    void FileStream::close()
    {
        close(false);
    }
    void FileStream::close(bool isBackElement)
    {
        if (auto sftp = sftp_.lock(); sftp)
        {
            if (!sftp->strand_->withinProcessingThread())
            {
                (void)
                    sftp->performPromise(
                            [this, isBackElement, sftp]() -> bool
                            {
                                closeInStrand(isBackElement);
                                return true;
                            }
                    ).get();
            }
            else
            {
                closeInStrand(isBackElement);
            }
        }
    }
    void FileStream::closeInStrand()
    {
        closeInStrand(false);
    }
    void FileStream::closeInStrand(bool isBackElement)
    {
        auto sftp = sftp_.lock();
        if (!sftp)
            return;
        assert(sftp->strand_->withinProcessingThread());
        // The transfer may only see that it ended after this, when it can no longer wait for its requests.
        if (discardInFlight_)
            std::exchange(discardInFlight_, {})(answeringFile());
        file_.reset();
        sftp->fileStreamRemoveItself(this, isBackElement);
    }
    std::function<void(sftp_file)> FileStream::makeFileDeleter()
    {
        return [this](sftp_file file)
        {
            if (auto sftp = this->sftp_.lock(); sftp)
            {
                // The final task of SftpSession::close, whose strand refuses tasks and which frees the session next.
                if (sftp->strand_->isFinalized() && sftp->strand_->withinProcessingThread() && sftp->session_)
                {
                    sftp_close(file);
                    return;
                }
                // This is safe because file is just a pointer, even if 'this' is deleted by this point.
                sftp->perform(
                    [file]()
                    {
                        sftp_close(file);
                    }
                );
            }
        };
    }
    std::expected<void, RemoteIo::RemoteError> FileStream::seekInStrand(std::size_t pos)
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        sftp_seek64(file_.get(), pos);
        return {};
    }
    std::future<std::expected<void, RemoteIo::RemoteError>> FileStream::seek(std::size_t pos)
    {
        return performPromise(
            [this, pos]()
            {
                return seekInStrand(pos);
            }
        );
    }
    std::expected<FileInformation, RemoteIo::RemoteError> FileStream::statInStrand()
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        std::unique_ptr<sftp_attributes_struct, decltype(&sftp_attributes_free)> attributes{
            awaitServer(sftp_fstat, file_.get()), sftp_attributes_free
        };
        if (attributes == nullptr)
            return std::unexpected(lastError());
        return fromSftpAttributes(attributes.get());
    }
    std::future<std::expected<FileInformation, RemoteIo::RemoteError>> FileStream::stat()
    {
        return performPromise(
            [this]()
            {
                return statInStrand();
            }
        );
    }
    std::expected<std::size_t, RemoteIo::RemoteError> FileStream::tellInStrand()
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        return static_cast<std::size_t>(sftp_tell64(file_.get()));
    }
    std::future<std::expected<std::size_t, RemoteIo::RemoteError>> FileStream::tell()
    {
        return performPromise(
            [this]()
            {
                return tellInStrand();
            }
        );
    }
    std::expected<void, RemoteIo::RemoteError> FileStream::rewindInStrand()
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        sftp_rewind(file_.get());
        return {};
    }
    std::future<std::expected<void, RemoteIo::RemoteError>> FileStream::rewind()
    {
        return performPromise(
            [this]()
            {
                return rewindInStrand();
            }
        );
    }
    RemoteIo::RemoteError FileStream::lastError() const
    {
        if (auto sftp = sftp_.lock(); sftp)
        {
            return sftp->lastError();
        }
        else
        {
            return toRemoteError(
                SftpError{
                    .message = "shared_ptr expired",
                    .wrapperError = WrapperErrors::SharedPtrDestroyed,
                }
            );
        }
    }
    std::expected<std::size_t, RemoteIo::RemoteError> FileStream::readSomeInStrand(char* buffer, std::size_t bufferSize)
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        const auto result = awaitServer(sftp_read, file_.get(), buffer, bufferSize);
        if (result < 0)
            return std::unexpected(lastError());
        return static_cast<std::size_t>(result);
    }
    std::future<std::expected<std::size_t, RemoteIo::RemoteError>>
    FileStream::readSome(char* buffer, std::size_t bufferSize)
    {
        return performPromise(
            [this, buffer, bufferSize]()
            {
                return readSomeInStrand(buffer, bufferSize);
            }
        );
    }

    std::future<std::expected<std::size_t, RemoteIo::RemoteError>>
    FileStream::readAll(std::function<bool(std::string_view data)> onReadFunc)
    {
        using ReadResult = std::expected<std::size_t, RemoteIo::RemoteError>;
        struct ReadState : public std::enable_shared_from_this<ReadState>
        {
            FileStream& stream;
            RemoteIo::BufferLease buffer;
            std::function<bool(std::string_view data)> callback;
            // A read that is refused, never pushed or dropped leaves the unfinished error when the state is gone.
            RemoteIo::Detail::PromiseTaskState<ReadResult, RemoteIo::UnfinishedTaskResult<ReadResult>> completion;
            std::size_t totalRead;

            ReadState(
                FileStream& stream,
                RemoteIo::BufferLease buffer,
                std::function<bool(std::string_view data)> callback
            )
                : stream{stream}
                , buffer{std::move(buffer)}
                , callback{std::move(callback)}
                , completion{RemoteIo::UnfinishedTaskResult<ReadResult>{}}
                , totalRead{0}
            {}

            void finish(ReadResult result)
            {
                auto finished = [&result]()
                {
                    return std::move(result);
                };
                completion.run(finished);
            }

            void onRead(std::make_signed_t<std::size_t> amount)
            {
                // The callback runs before the promise is set: the waiting caller may destroy what it captured.
                if (amount < 0)
                {
                    const auto error = stream.lastError();
                    callback({});
                    finish(std::unexpected(error));
                    return;
                }

                if (amount == 0)
                {
                    callback({});
                    finish(totalRead);
                    return;
                }

                totalRead += amount;

                if (!callback({buffer.data(), static_cast<std::size_t>(amount)}))
                {
                    finish(totalRead);
                    return;
                }

                doRead();
            }

            void doRead()
            {
                stream.perform(
                    [state = shared_from_this()]()
                    {
                        if (!state->stream.file_)
                        {
                            state->finish(
                                std::unexpected(toRemoteError(
                                    SftpError{
                                        .message = "File is null",
                                        .wrapperError = WrapperErrors::FileNull,
                                    }
                                ))
                            );
                            return;
                        }
                        state->onRead(state->stream.awaitServer(
                            sftp_read, state->stream.file_.get(), state->buffer.data(), state->buffer.size()
                        ));
                    }
                );
            }
        };

        auto sftp = sftp_.lock();
        if (!sftp)
        {
            std::promise<std::expected<std::size_t, RemoteIo::RemoteError>> promise{};
            promise.set_value(
                std::unexpected(toRemoteError(
                    SftpError{
                        .message = "Owner is null",
                        .wrapperError = WrapperErrors::OwnerNull,
                    }
                ))
            );
            return promise.get_future();
        }

        auto lease = sftp->bufferProvider().leaseForTransfer(readLengthLimit(), readLengthLimit());
        if (lease.empty())
        {
            std::promise<std::expected<std::size_t, RemoteIo::RemoteError>> promise{};
            promise.set_value(
                std::unexpected(toRemoteError(
                    SftpError{
                        .message = "No buffer available from pool",
                        .wrapperError = WrapperErrors::BufferUnavailable,
                    }
                ))
            );
            return promise.get_future();
        }

        auto state = std::make_shared<ReadState>(*this, std::move(lease), std::move(onReadFunc));
        auto future = state->completion.future();
        state->doRead();
        return future;
    }
    std::size_t FileStream::writeLengthLimit() const
    {
        return limits_.max_write_length;
    }
    std::size_t FileStream::readLengthLimit() const
    {
        return limits_.max_read_length;
    }
    void FileStream::writePart(
        std::string_view toWrite,
        std::function<void(std::expected<void, RemoteIo::RemoteError>&&)> onWriteComplete
    )
    {
        perform(
            [this, toWrite, onWriteComplete = std::move(onWriteComplete)]()
            {
                if (!file_)
                {
                    return onWriteComplete(
                        std::unexpected(
                            toRemoteError(SftpError{.message = "File is null", .wrapperError = WrapperErrors::FileNull})
                        )
                    );
                }

                const auto written =
                    awaitServer(sftp_write, file_.get(), toWrite.data(), std::min(toWrite.size(), writeLengthLimit()));

                if (written < 0)
                    return onWriteComplete(std::unexpected(lastError()));

                if (static_cast<std::size_t>(written) == toWrite.size())
                    return onWriteComplete({});

                if (written == 0 && !toWrite.empty())
                {
                    return onWriteComplete(
                        std::unexpected(toRemoteError(
                            SftpError{
                                .message = "Failed to write any data",
                                .wrapperError = WrapperErrors::ShortWrite,
                            }
                        ))
                    );
                }

                writePart(toWrite.substr(written), std::move(onWriteComplete));
            }
        );
    }
    RemoteIo::ProcessingStrand* FileStream::strand() const
    {
        auto sftp = sftp_.lock();
        return sftp ? sftp->strand_.get() : nullptr;
    }
    std::expected<void, RemoteIo::RemoteError> FileStream::writeInStrand(std::string_view data)
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        while (!data.empty())
        {
            const auto chunk = std::min(data.size(), writeLengthLimit());
            const auto written = awaitServer(sftp_write, file_.get(), data.data(), chunk);
            if (written < 0)
                return std::unexpected(lastError());
            if (written == 0)
                return std::unexpected(toRemoteError(
                    SftpError{
                        .message = "Failed to write any data",
                        .wrapperError = WrapperErrors::ShortWrite,
                    }
                ));
            data.remove_prefix(static_cast<std::size_t>(written));
        }
        return {};
    }

    std::future<std::expected<void, RemoteIo::RemoteError>> FileStream::write(std::string_view data)
    {
        // Short easy path:
        if (data.size() <= writeLengthLimit())
        {
            return performPromise(
                [this, data]() -> std::expected<void, RemoteIo::RemoteError>
                {
                    VERIFY_FILE_STREAM();
                    const auto written = awaitServer(sftp_write, file_.get(), data.data(), data.size());
                    if (written < 0)
                        return std::unexpected(lastError());
                    return {};
                }
            );
        }

        // Write in chunks for large data. A chunk that is refused, never pushed or dropped leaves the unfinished error:
        using WriteResult = std::expected<void, RemoteIo::RemoteError>;
        auto state = std::make_shared<
            RemoteIo::Detail::PromiseTaskState<WriteResult, RemoteIo::UnfinishedTaskResult<WriteResult>>>(
            RemoteIo::UnfinishedTaskResult<WriteResult>{}
        );
        auto future = state->future();
        writePart(
            data,
            [state](WriteResult&& result)
            {
                auto finished = [&result]()
                {
                    return std::move(result);
                };
                state->run(finished);
            }
        );
        return future;
    }
    std::expected<void, RemoteIo::RemoteError> FileStream::finishInStrand()
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        VERIFY_FILE_STREAM();
        if (discardInFlight_)
            std::exchange(discardInFlight_, {})(answeringFile());
        // sftp_close frees the file even when the server refuses the CLOSE.
        if (awaitServer(sftp_close, file_.release()) != SSH_NO_ERROR)
            return std::unexpected(lastError());
        return {};
    }
    sftp_file FileStream::release()
    {
        sftp_.reset();
        limits_ = {};
        return file_.release();
    }
    template <typename PipelineT>
    void FileStream::watchInFlight(std::shared_ptr<PipelineT> const& pipeline)
    {
        discardInFlight_ = [weakPipeline = std::weak_ptr<PipelineT>{pipeline}](sftp_file file)
        {
            if (auto pipeline = weakPipeline.lock(); pipeline)
            {
                pipeline->discard(file);
                pipeline->markFileClosed();
            }
        };
    }
    std::shared_ptr<RemoteIo::AsyncTransferContext> FileStream::makeTransferContext()
    {
        return std::make_shared<RemoteIo::AsyncTransferContext>(
            [weakStream = weak_from_this()]()
            {
                if (auto stream = weakStream.lock(); stream)
                {
                    if (auto sftp = stream->sftp_.lock(); sftp)
                        sftp->strand_->wake();
                }
            }
        );
    }

    std::expected<std::shared_ptr<RemoteIo::AsyncTransferContext>, RemoteIo::RemoteError> FileStream::readAsyncInStrand(
        SignedSizeType totalFileSize,
        char* buffer,
        SignedSizeType bufferSize,
        std::function<bool(SignedSizeType)> onRead
    )
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        auto context = makeTransferContext();
        auto pipeline = std::make_shared<ReadPipeline>(largestRequest(bufferSize, readLengthLimit()));
        watchInFlight(pipeline);
        // Made by the task, which has the session and its limiter.
        auto throttle = std::make_shared<std::optional<RemoteIo::TransferThrottle>>();
        const bool pushed = strand()->pushPermanentTask(
            [weakStream = weak_from_this(),
             buffer,
             bufferSize,
             onRead = std::move(onRead),
             context,
             totalFileSize,
             pipeline,
             throttle]() -> TaskStatus
            {
                auto stream = weakStream.lock();
                auto sftp = stream ? stream->sftp_.lock() : nullptr;
                // Waiting needs the open file of a channel that still answers, without it the requests are only freed.
                const auto discardPipeline = [&]()
                {
                    pipeline->discard(stream ? stream->answeringFile() : nullptr);
                };
                const auto failTransfer = [&](RemoteIo::RemoteError const& error)
                {
                    context->fail(error);
                    return TaskStatus::Done;
                };
                const auto failWith = [&](RemoteIo::RemoteError const& error)
                {
                    discardPipeline();
                    return failTransfer(error);
                };

                if (context->hasEnded())
                {
                    discardPipeline();
                    return TaskStatus::Done;
                }
                // Answers in flight wait in the session while paused, so nothing moves until resumed.
                if (context->paused())
                {
                    pipeline->window().restartSample();
                    return TaskStatus::Idle;
                }
                if (!stream)
                    return failTransfer(expiredError("File stream"));
                if (!sftp)
                    return failWith(expiredError("SFTP session"));
                if (!*throttle)
                    throttle->emplace(
                        sftp->rateLimiter(),
                        RemoteIo::TransferDirection::Download,
                        RemoteIo::TransferRateLimiter::smallestTurn
                    );
                const auto target = sftp->chunkController().targetCallDuration();
                if (stream->strand()->cycleElapsed() > target)
                    return TaskStatus::Busy;

                auto* const file = stream->file_.get();
                if (file == nullptr || pipeline->fileClosed())
                    return failWith(closedError());
                const auto fillPipeline = [&]() -> std::expected<void, RemoteIo::RemoteError>
                {
                    const auto unrequested = totalFileSize - context->bytesTransferred() - pipeline->inFlightBytes();
                    return pipeline->fill(*sftp, file, unrequested, **throttle);
                };

                if (auto filled = fillPipeline(); !filled)
                    return failWith(std::move(filled).error());

                // Requests stay in flight between turns, so a quarter window per turn moves as much as
                // a whole one and hands the thread to other tasks four times as often.
                const auto turnStart = std::chrono::steady_clock::now();
                const auto turnBudget = std::max<SignedSizeType>(targetBytesPerTurn, pipeline->window().windowBytes() / 4);
                SignedSizeType turnBytes = 0;
                while (
                    !pipeline->empty() && !context->paused() && !context->hasEnded() && turnBytes < turnBudget &&
                    !(turnBytes > 0 && turnExpired(turnStart, target))
                )
                {
                    const auto received = pipeline->receiveOldest(*sftp, buffer, bufferSize);
                    if (!received)
                        return failWith(received.error());
                    if (received->received == 0)
                    {
                        // The remote file is shorter than listed. Finalizing would replace the
                        // destination with a truncated copy.
                        context->calculateBytesPerSecond();
                        return failWith(toRemoteError(
                            SftpError{
                                .message = "The remote file ended before the expected size was read",
                                .wrapperError = WrapperErrors::UnexpectedEndOfFile,
                            }
                        ));
                    }
                    pipeline->window().recordCompleted(received->received, std::chrono::steady_clock::now(), target);
                    if (!onRead(received->received))
                    {
                        return failWith(toRemoteError(
                            SftpError{
                                .message = "Storing the received data failed",
                                .wrapperError = WrapperErrors::LocalIoFailure,
                            }
                        ));
                    }
                    context->addBytesTransferred(received->received);
                    turnBytes += received->received;
                    if (pipeline->fileClosed())
                        return failWith(closedError());

                    if (received->received < received->requested)
                    {
                        // A short answer leaves a gap before the requests after it, which is asked for next.
                        if (auto requested = pipeline->requestGap(*sftp, file, *received); !requested)
                            return failWith(std::move(requested).error());
                    }
                    if (auto filled = fillPipeline(); !filled)
                        return failWith(std::move(filled).error());
                }

                context->calculateBytesPerSecond();
                context->reportProgress();
                if (context->bytesTransferred() >= totalFileSize && pipeline->empty())
                {
                    context->complete();
                    return TaskStatus::Done;
                }
                return afterTurn(*pipeline, **throttle, *stream->strand());
            }
        ).first;
        if (!pushed)
            return std::unexpected(toRemoteError(
                SftpError{
                    .message = "Failed to push permanent task",
                    .wrapperError = WrapperErrors::TaskPushFailed,
                }
            ));
        return context;
    }

    std::future<std::expected<std::shared_ptr<RemoteIo::AsyncTransferContext>, RemoteIo::RemoteError>>
    FileStream::readAsync(
        SignedSizeType totalFileSize,
        char* buffer,
        SignedSizeType bufferSize,
        std::function<bool(SignedSizeType)> onRead
    )
    {
        return performPromise(
            [this, totalFileSize, buffer, bufferSize, onRead = std::move(onRead)]() mutable
            {
                return readAsyncInStrand(totalFileSize, buffer, bufferSize, std::move(onRead));
            }
        );
    }

    std::expected<std::shared_ptr<RemoteIo::AsyncTransferContext>, RemoteIo::RemoteError>
    FileStream::writeAsyncInStrand(
        SignedSizeType totalFileSize,
        char* buffer,
        SignedSizeType bufferSize,
        std::function<SignedSizeType(SignedSizeType)> doRead
    )
    {
        if (auto sftp = sftp_.lock(); sftp)
            assert(sftp->strand_->withinProcessingThread());
        auto context = makeTransferContext();
        auto pipeline = std::make_shared<WritePipeline>(largestRequest(bufferSize, writeLengthLimit()));
        watchInFlight(pipeline);
        // Made by the task, which has the session and its limiter.
        auto throttle = std::make_shared<std::optional<RemoteIo::TransferThrottle>>();
        const bool pushed = strand()->pushPermanentTask(
            [weakStream = weak_from_this(),
             buffer,
             doRead = std::move(doRead),
             context,
             totalFileSize,
             pipeline,
             throttle]() -> TaskStatus
            {
                auto stream = weakStream.lock();
                auto sftp = stream ? stream->sftp_.lock() : nullptr;
                // Waiting needs the open file of a channel that still answers, without it the requests are only freed.
                const auto discardPipeline = [&]()
                {
                    pipeline->discard(stream ? stream->answeringFile() : nullptr);
                };
                const auto failTransfer = [&](RemoteIo::RemoteError const& error)
                {
                    context->fail(error);
                    return TaskStatus::Done;
                };
                const auto failWith = [&](RemoteIo::RemoteError const& error)
                {
                    discardPipeline();
                    return failTransfer(error);
                };

                if (context->hasEnded())
                {
                    discardPipeline();
                    return TaskStatus::Done;
                }
                // Answers in flight wait in the session while paused, so nothing moves until resumed.
                if (context->paused())
                {
                    pipeline->window().restartSample();
                    return TaskStatus::Idle;
                }
                if (!stream)
                    return failTransfer(expiredError("File stream"));
                if (!sftp)
                    return failWith(expiredError("SFTP session"));
                if (!*throttle)
                    throttle->emplace(
                        sftp->rateLimiter(),
                        RemoteIo::TransferDirection::Upload,
                        RemoteIo::TransferRateLimiter::smallestTurn
                    );
                const auto target = sftp->chunkController().targetCallDuration();
                if (stream->strand()->cycleElapsed() > target)
                    return TaskStatus::Busy;

                auto* const file = stream->file_.get();
                if (file == nullptr || pipeline->fileClosed())
                    return failWith(closedError());
                const auto fillPipeline = [&]() -> std::expected<void, RemoteIo::RemoteError>
                {
                    const auto unsent = totalFileSize - context->bytesTransferred() - pipeline->inFlightBytes();
                    return pipeline->fill(*sftp, file, unsent, buffer, doRead, **throttle);
                };

                if (auto filled = fillPipeline(); !filled)
                    return failWith(std::move(filled).error());

                const auto turnStart = std::chrono::steady_clock::now();
                const auto turnBudget = std::max<SignedSizeType>(targetBytesPerTurn, pipeline->window().windowBytes() / 4);
                SignedSizeType turnBytes = 0;
                while (
                    !pipeline->empty() && !context->paused() && !context->hasEnded() && turnBytes < turnBudget &&
                    !(turnBytes > 0 && turnExpired(turnStart, target))
                )
                {
                    const auto written = pipeline->completeOldest(*sftp);
                    if (!written)
                        return failWith(written.error());
                    pipeline->window().recordCompleted(*written, std::chrono::steady_clock::now(), target);
                    context->addBytesTransferred(*written);
                    turnBytes += *written;
                    if (auto filled = fillPipeline(); !filled)
                        return failWith(std::move(filled).error());
                }

                context->calculateBytesPerSecond();
                context->reportProgress();
                if (context->bytesTransferred() >= totalFileSize && pipeline->empty())
                {
                    context->complete();
                    return TaskStatus::Done;
                }
                return afterTurn(*pipeline, **throttle, *stream->strand());
            }
        ).first;
        if (!pushed)
            return std::unexpected(toRemoteError(
                SftpError{
                    .message = "Failed to push permanent task",
                    .wrapperError = WrapperErrors::TaskPushFailed,
                }
            ));
        return context;
    }

    std::future<std::expected<std::shared_ptr<RemoteIo::AsyncTransferContext>, RemoteIo::RemoteError>>
    FileStream::writeAsync(
        SignedSizeType totalFileSize,
        char* buffer,
        SignedSizeType bufferSize,
        std::function<SignedSizeType(SignedSizeType)> doRead
    )
    {
        return performPromise(
            [this, totalFileSize, buffer, bufferSize, doRead = std::move(doRead)]() mutable
            {
                return writeAsyncInStrand(totalFileSize, buffer, bufferSize, std::move(doRead));
            }
        );
    }
}
