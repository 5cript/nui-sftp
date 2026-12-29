#pragma once

#include <utility/describe.hpp>
#include <backend/sftp/path_claims.hpp>
#include <backend/sftp/written_files.hpp>
#include <shared_data/file_operations/compared_state.hpp>
#include <shared_data/file_operations/operation_type.hpp>
#include <shared_data/file_operations/operation_error_type.hpp>
#include <shared_data/file_operations/operation_error.hpp>
#include <shared_data/file_operations/operation_state.hpp>
#include <remote_io/async/processing_strand.hpp>
#include <remote_io/async/transfer_context.hpp>
#include <remote_io/remote_file_system.hpp>
#include <remote_io/transfer_rate_limiter.hpp>
#include <log/log.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <concepts>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

template <>
struct RemoteIo::UnfinishedTaskResult<SharedData::OperationError>
{
    SharedData::OperationError operator()() const
    {
        return SharedData::OperationError{
            .type = SharedData::OperationErrorType::ChannelClosed,
            .extraInfo = "The task did not finish, the SFTP session is closed or its thread stopped",
        };
    }
};

class Operation
{
  public:
    Operation() = default;
    Operation(Operation const&) = delete;
    Operation& operator=(Operation const&) = delete;
    Operation(Operation&&) = delete;
    Operation& operator=(Operation&&) = delete;

    virtual ~Operation() = default;

    using ErrorType = SharedData::OperationErrorType;
    using Error = SharedData::OperationError;

    virtual SharedData::OperationType type() const = 0;

    template <typename FunctionT>
    auto visit(FunctionT&& func) const;

    virtual RemoteIo::ProcessingStrand* strand() const = 0;

    virtual void pause(bool)
    {
        /* noop */
    }

    /**
     * @brief The temporary files a canceled transfer left for a later transfer to continue.
     */
    struct KeptPartialFiles
    {
        std::vector<std::filesystem::path> local{};
        std::vector<Paths::RemotePath> remote{};

        bool empty() const
        {
            return local.empty() && remote.empty();
        }

        void append(KeptPartialFiles const& other)
        {
            local.insert(local.end(), other.local.begin(), other.local.end());
            remote.insert(remote.end(), other.remote.begin(), other.remote.end());
        }

        /**
         * @brief Removes the files that @p others has too.
         * @return How many.
         */
        std::size_t leaveOut(KeptPartialFiles others)
        {
            const auto leaveOutIn = [](auto& paths, auto& otherPaths)
            {
                std::ranges::sort(otherPaths);
                return std::erase_if(
                    paths,
                    [&otherPaths](auto const& path)
                    {
                        return std::ranges::binary_search(otherPaths, path);
                    }
                );
            };
            return leaveOutIn(local, others.local) + leaveOutIn(remote, others.remote);
        }
    };

    /**
     * @brief The partial files on this machine and on @p server that @p files says are written now.
     */
    static KeptPartialFiles partialFilesIn(WrittenFiles const& files, std::string const& server);

    /**
     * @brief The temporary files this operation writes, or will write once it starts. Nobody else may delete them.
     */
    virtual KeptPartialFiles partialFilesInUse() const
    {
        return {};
    }

    /**
     * @brief The next cancel keeps the partial files, whatever the options say. Called before cancel(true).
     */
    virtual void keepPartialFiles()
    {
        /* noop */
    }

    /**
     * @brief The next cancel deletes the partial files like a transfer with doCleanup on, whatever the options say.
     *        Called before cancel(true).
     */
    virtual void deletePartialFiles()
    {
        /* noop */
    }

    /**
     * @brief What a cancel now leaves to continue, nothing for an operation that deletes its partial files on cancel
     *        or transfers no files. Only files the operation wrote or inherited, so it may be empty. Asked before
     *        cancel().
     */
    virtual std::optional<KeptPartialFiles> keptPartialFiles() const
    {
        return std::nullopt;
    }

    /**
     * @brief The temporary files that stay behind when the connection is lost now: what this operation wrote on a
     *        server, and what it wrote locally unless its options delete that. Empty for one that transfers no files.
     */
    virtual KeptPartialFiles partialFilesAfterLoss() const
    {
        return {};
    }

    /**
     * @brief The operation goes on with the work of one whose connection was lost, which left @p partialFiles. They are
     *        its own from now on: a cancel that deletes partial files deletes them, even before it opened them. Called
     *        before the first work.
     */
    virtual void inheritPartialFiles([[maybe_unused]] KeptPartialFiles partialFiles)
    {
        /* noop */
    }

    template <typename FunctionT>
    bool perform(FunctionT&& func)
    {
        if (auto* theStrand = strand(); theStrand)
            return theStrand->pushTask(std::forward<FunctionT>(func));
        else
        {
            Log::error("Operation: Cannot perform task on strand, no processing strand available.");
            return false;
        }
    }

    using OperationState = SharedData::OperationState;

    OperationState state() const
    {
        return state_;
    }

    /**
     * @brief Can parallel actions go beyond this operation?
     *
     * @return true Cannot progress beyond this operation.
     * @return false Can progress beyond this operation.
     */
    virtual bool isBarrier() const noexcept = 0;

    /**
     * @brief Goes to the front of its queue, behind those there that do too: a document's save, which the user waits
     *        for.
     */
    virtual bool queuesFirst() const noexcept
    {
        return false;
    }

    /**
     * @brief How much parallel work does this operation do.
     *
     * @param parallel Maximum parallelism allowed.
     * @return The amount of parallel work that can be done maxed by parallel parameter.
     */
    virtual int parallelWorkDoable(int parallel) const noexcept = 0;

    /**
     * @brief Tells the operation how many transfer slots the queue granted it for the next work step.
     *        Only operations that answer more than 1 in @ref parallelWorkDoable care.
     *
     * @param slots Granted slots, at least 1.
     */
    virtual void setParallelBudget(int)
    {
        /* noop */
    }

    enum class WorkStatus
    {
        /** @brief Work again right away. */
        MoreWork,
        Complete,
        /** @brief Nothing to do until the operation's wake is called, by a transfer that progressed or ended. */
        Waiting,
    };

    /**
     * @brief Sets what the operation calls when it has work again after answering Waiting. Callable from any thread.
     */
    void setWake(std::function<void()> wake)
    {
        wake_ = std::move(wake);
    }

    bool hasWake() const noexcept
    {
        return static_cast<bool>(wake_);
    }

    /**
     * @brief Sets what the operation calls to be woken at a time, after it answered Waiting for its turn at the
     *        transfer rate limit. Callable from any thread.
     */
    void setWakeAt(std::function<void(std::chrono::steady_clock::time_point)> wakeAt)
    {
        wakeAt_ = std::move(wakeAt);
    }

    /**
     * @brief The list a transfer lines up in for its destination, and what it needs for that.
     */
    struct FileLine
    {
        std::shared_ptr<WrittenFiles> files{};
        /** @brief See WrittenFiles::Place::server. */
        std::string server{};
        /**
         * @brief A transfer that waited for its destination overwrites what the other one put there. It was added
         *        while the destination was free, so nobody could ask. Off for the files of a bulk, which has an answer
         *        for all of them.
         */
        bool overwritesAwaited{true};
    };

    /**
     * @brief Sets the list of the files that are written, shared by all queues, when the operation is queued. Without
     *        it nothing waits. Only the first call counts.
     */
    void fileLine(FileLine line)
    {
        if (fileLine_.files)
            return;
        fileLine_ = std::move(line);
        if (auto writer = this->writer(); writer && fileLine_.files)
            turn_ = fileLine_.files->queue(*std::move(writer));
    }

    /**
     * @brief The places in the lines for the destinations, for the time after a cancel or a lost connection until the
     *        operation is queued again. Called before cancel().
     */
    virtual WrittenFiles::Turns turnsForLater() const
    {
        if (turn_)
            return {turn_->successor()};
        if (stoppedTurn_)
            return {stoppedTurn_};
        return {};
    }

    /**
     * @brief The operation goes on with one that left @p turns, see turnsForLater. Called before the first work.
     */
    virtual void inheritTurns(WrittenFiles::Turns turns)
    {
        std::erase_if(
            turns,
            [this](auto const& turn)
            {
                return continuesTurn(*turn);
            }
        );
    }

    /**
     * @return Whether @p earlier is a place in the line for the destination of this operation, which has it now.
     */
    bool continuesTurn(WrittenFiles::Turn const& earlier)
    {
        return turn_ && turn_->continues(earlier);
    }

    /**
     * @brief The partial files of @p turns that others wrote since, they do not belong to the operation any more.
     */
    static KeptPartialFiles partialFilesOthersWrote(WrittenFiles::Turns const& turns);

    /**
     * @brief Whether the operation has nothing to do before another transfer to its destination ended. It needs no
     *        transfer slot meanwhile, its wake is called then.
     */
    virtual bool waitsForFile() const
    {
        return turn_ && turn_->waits();
    }

    /**
     * @brief The source of the transfer it waits for, see waitsForFile. Empty when no single path tells it.
     */
    virtual std::string awaitedSource() const
    {
        return turn_ ? turn_->currentSource() : std::string{};
    }

    /**
     * @brief What the operation reads, writes and removes. Asked once, before its first work step.
     */
    virtual PathClaims::Uses uses() const
    {
        return {};
    }

    /**
     * @brief Claims what the operation uses until it is destroyed, unless it goes on with the claim of an earlier one.
     *        Only the first call does, so a queue has to make it in the order of its operations.
     * @return Whether the operation has to wait from now on, its wake is called once it may work.
     */
    bool claimUses()
    {
        if (std::exchange(hasClaimed_, true) || !fileLine_.files)
            return false;
        if (claim_)
            claim_->wakeWith(wake_);
        else
            claim_ = fileLine_.files->claims().claim(uses(), wake_);
        return isHeldUp();
    }

    bool hasClaimed() const noexcept
    {
        return hasClaimed_;
    }

    /**
     * @brief Gives the claim back, the next claimUses() makes one behind all others.
     */
    void claimAnew()
    {
        claim_.reset();
        hasClaimed_ = false;
    }

    /**
     * @brief What the operation claimed, for the time after a lost connection until it is queued again. nullptr when it
     *        claimed nothing.
     */
    std::shared_ptr<PathClaims::Claim> const& claimForLater() const noexcept
    {
        return claim_;
    }

    /**
     * @brief The operation goes on with one that left @p claim, see claimForLater. Called before claimUses().
     */
    void inheritClaim(std::shared_ptr<PathClaims::Claim> claim)
    {
        if (!claim)
            return;
        claim_ = std::move(claim);
        claim_->interrupted(false);
    }

    /**
     * @brief Ends the claim of an operation that failed, also in part, see PathClaims::Claim::fail.
     */
    void failClaim()
    {
        if (const auto claim = std::exchange(claim_, nullptr); claim)
            claim->fail();
    }

    /**
     * @brief Lets @p other wait for this operation instead of the other way round, see PathClaims::Claim::goAheadOf.
     *        One that began its work does not wait any more.
     */
    void goAheadOf(Operation& other)
    {
        if (claim_ && other.claim_ && !other.hasBegun_)
            claim_->goAheadOf(*other.claim_);
    }

    /**
     * @brief The queue lets the operation work from now on.
     */
    void begin() noexcept
    {
        hasBegun_ = true;
    }

    /**
     * @brief Whether the operation may not work yet, because an earlier one uses the same paths.
     */
    bool isHeldUp() const
    {
        return claim_ && claim_->waits();
    }

    /**
     * @brief Whether the operation has nothing to do before another one ended, see waitsForFile and isHeldUp.
     */
    bool waitsForOthers() const
    {
        return isHeldUp() || waitsForFile();
    }

    /**
     * @brief The operation it waits for, see waitsForOthers. Its path is empty when no single one tells it.
     */
    PathClaims::Awaited awaited() const
    {
        return isHeldUp() ? claim_->awaited() : PathClaims::Awaited{.path = awaitedSource()};
    }

    /**
     * @brief Whether the operation waits for one that failed. Only the user can let it go on, see claimAnew().
     */
    bool awaitsFailed() const
    {
        return claim_ && claim_->awaited().state == SharedData::AwaitedState::Failed;
    }

    /**
     * @brief Performs work for the operation depending on the operation type.
     *
     * Call site is free to run this from any thread — implementations that need the SFTP
     * processing strand must push into it themselves. Prefer calling @ref workInStrand from
     * @ref OperationQueue so that several operations share a single strand umbrella.
     *
     * @return std::expected<bool, Error>, true if it wants to be retriggered without delay.
     */
    virtual std::expected<WorkStatus, Error> work() = 0;

    /**
     * @brief In-strand variant of @ref work. Runs one step of the state machine assuming the
     * caller has already hopped into the SFTP processing strand.
     *
     * Default implementation forwards to @ref work so legacy operations keep working — only
     * operations that have been converted to SFTP *InStrand primitives should override this.
     *
     * @return std::expected<WorkStatus, Error>
     */
    virtual std::expected<WorkStatus, Error> workInStrand()
    {
        return work();
    }

    /**
     * @brief Whether this operation needs the SFTP processing strand to make progress.
     *
     * Ops that return false (e.g. pure local filesystem scans) are driven directly on the
     * queue's caller thread and skipped when the queue builds its batched strand umbrella.
     *
     * @return true if @ref workInStrand must run on the SFTP processing strand.
     */
    virtual bool usesStrand() const noexcept
    {
        return true;
    }

    /**
     * @brief Cancels the operation.
     *
     * @return std::expected<void, Error>
     */
    virtual std::expected<void, Error> cancel(bool adoptCancelState) = 0;

    template <typename T = void>
    std::expected<T, Error> enterErrorState(Error error)
    {
        state_ = OperationState::Failed;
        error_ = std::move(error);
        const auto cancelResult = cancel(false);
        if (!cancelResult.has_value())
        {
            Log::error("Operation: Failed to cancel operation: {}", cancelResult.error().toString());
            // If cancel fails, we still want to call the completion callback.
        }
        return std::unexpected(error_.value());
    }

  public:
    /**
     * @brief The error of a finished transfer that could not be moved into place on the server: FileExists when the
     *        destination exists and may not be replaced.
     */
    static Error remoteMoveError(RemoteIo::RemoteError error)
    {
        if (error.kind == RemoteIo::RemoteErrorKind::AlreadyExists)
            return Error{.type = ErrorType::FileExists};
        return Error{.type = ErrorType::SftpError, .remoteError = std::move(error)};
    }

    /**
     * @brief The error of a finished transfer that could not be moved into place on this machine: FileExists when the
     *        destination exists and may not be replaced.
     */
    static Error localMoveError(std::error_code error)
    {
        if (error == std::errc::file_exists)
            return Error{.type = ErrorType::FileExists};
        return Error{.type = ErrorType::RenameFailure};
    }

    /**
     * @brief The level a failure with @p error is logged at: a destination that changed since its compare is no error,
     *        the compare kept it on purpose and the owner of the operation reports it.
     */
    static Log::Level failureLevelOf(Error const& error)
    {
        return error.type == ErrorType::ChangedSinceCompare ? Log::Level::Warning : Log::Level::Error;
    }

  protected:
    /**
     * @brief How many of the next @p wanted bytes of content the transfer rate limit of @p fileSystem permits now,
     *        for a step that moves them with blocking calls. The step moves no more than that and says with
     *        contentMoved() how many it moved, what it did not move stays permitted for the next step. Without a
     *        value the step has to wait: the queue wakes the operation at its turn and the caller answers
     *        WorkStatus::Waiting.
     *
     * @param direction The way the content of this operation moves, the same in every call.
     * @param now The time of the call, a test passes its own.
     */
    std::optional<std::size_t> permittedContent(
        std::weak_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem,
        RemoteIo::TransferDirection direction,
        std::size_t wanted,
        std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
    )
    {
        if (wanted == 0u)
            return 0u;
        if (!contentThrottle_)
        {
            const auto locked = fileSystem.lock();
            // The step reports the missing file system itself.
            if (!locked)
                return wanted;
            // Every piece is a call of its own, the rest of a turn goes with the next one.
            contentThrottle_.emplace(locked->rateLimiter(), direction, RemoteIo::TransferRateLimiter::smallestTurn);
        }
        const auto permitted = contentThrottle_->permit(wanted, now);
        if (permitted > 0u)
            return permitted;
        if (wakeAt_)
            wakeAt_(contentThrottle_->readyAt());
        return std::nullopt;
    }

    /**
     * @brief Takes the @p bytes a step moved off what permittedContent() permitted.
     */
    void contentMoved(std::size_t bytes)
    {
        if (contentThrottle_)
            contentThrottle_->moved(bytes);
    }

    /**
     * @brief Lets @p context wake the queue when it progresses or ends.
     */
    void observeTransfer(RemoteIo::AsyncTransferContext& context) const
    {
        context.observe(wake_);
    }

    /**
     * @brief An open of @p path in @p mode that wakes the queue after it failed with Busy, see waitsForConnection.
     */
    RemoteIo::OpenFile wakingOpen(
        Paths::RemotePath path,
        RemoteIo::OpenMode mode,
        std::filesystem::perms permissions = RemoteIo::OpenFile{}.permissions
    )
    {
        connectionFreed_ = std::make_shared<std::atomic_bool>(false);
        awaitsConnection_ = false;
        return RemoteIo::OpenFile{
            .path = std::move(path),
            .mode = mode,
            .permissions = permissions,
            .wakeWhenFree = [freed = connectionFreed_, wake = wake_]()
            {
                freed->store(true);
                if (wake)
                    wake();
            },
        };
    }

    /**
     * @brief Whether @p error is an open that found every connection taken: the operation answers Waiting and opens
     *        again once the file system woke it, an open from wakingOpen passed the wake.
     */
    static bool waitsForConnection(Error const& error)
    {
        return error.remoteError.has_value() && error.remoteError->kind == RemoteIo::RemoteErrorKind::Busy;
    }

    /**
     * @brief @p error of an open from wakingOpen, logged after @p what: at Debug when it waits for a connection,
     *        which the caller waits out, else at failureLevelOf.
     */
    static Error loggedOpenFailure(Error error, std::string_view what, Log::Toast toast = Log::Toast::Show)
    {
        const auto level = waitsForConnection(error) ? Log::Level::Debug : failureLevelOf(error);
        Log::log(level, toast, "{}: {}", what, error.remoteError ? error.remoteError->message : std::string{});
        return error;
    }

    /**
     * @brief Waits for the connection the latest wakingOpen found taken: awaitsConnection holds until its wake was
     *        called.
     */
    WorkStatus awaitConnection()
    {
        awaitsConnection_ = true;
        return WorkStatus::Waiting;
    }

    /**
     * @brief Whether the operation still waits for a connection, see awaitConnection. A work step meanwhile answers
     *        Waiting without opening again: the queue works every operation whenever another one progressed.
     */
    bool awaitsConnection() const
    {
        return awaitsConnection_ && connectionFreed_ && !connectionFreed_->load();
    }

    FileLine const& fileLine() const
    {
        return fileLine_;
    }

    PathClaims::Use use(Paths::RemotePath const& path, PathClaims::Purpose purpose, bool withContent) const
    {
        return {.server = fileLine_.server, .path = path.value(), .purpose = purpose, .withContent = withContent};
    }

    static PathClaims::Use use(Paths::LocalPath const& path, PathClaims::Purpose purpose, bool withContent)
    {
        return {.path = path.toUtf8(), .purpose = purpose, .withContent = withContent};
    }

    /**
     * @brief Those that wait for the file at @p remote and @p local alone need not wait for the end of the operation.
     */
    void noLongerUses(Paths::RemotePath const& remote, Paths::LocalPath const& local)
    {
        if (claim_)
            claim_->drop({{fileLine_.server, remote.value()}, {std::string{}, local.toUtf8()}});
    }

    /**
     * @brief The partial files of the transfers whose turn it is, on the server and on this machine.
     */
    KeptPartialFiles partialFilesOfOthers() const
    {
        return fileLine_.files ? partialFilesIn(*fileLine_.files, fileLine_.server) : KeptPartialFiles{};
    }

    /**
     * @brief What the operation writes and where, for the line of its destination. Nothing for one that writes no
     *        single file.
     */
    virtual std::optional<WrittenFiles::Writer> writer() const
    {
        return std::nullopt;
    }

    /**
     * @brief Lines up for the destination unless the operation did already.
     * @return Nothing once it may write there. Else what the work step answers: MoreWork first, which lets the queue
     *         give the slot to another operation, then Waiting.
     */
    std::optional<WorkStatus> awaitTurn()
    {
        if (!turn_)
            return std::nullopt;
        const bool linesUp = turn_->lineUp(wake_);
        if (turn_->hasCome())
            return std::nullopt;
        return linesUp ? WorkStatus::MoreWork : WorkStatus::Waiting;
    }

    /**
     * @brief Whether the partial file that this operation wrote or inherited is still its own: no other transfer writes
     *        it or did since. Lines up for the destination unless the operation did already, so it stays that way until
     *        the line is left. Nobody can tell after that.
     */
    bool ownsPartialFile()
    {
        return !stoppedTurn_ && !othersWrotePartialFile() && !awaitTurn();
    }

    /**
     * @brief Whether the partial file that is there was written by another transfer since this one was queued.
     */
    bool othersWrotePartialFile() const
    {
        auto const& turn = turn_ ? turn_ : stoppedTurn_;
        return turn && turn->othersWrote();
    }

    /**
     * @brief Whether the partial file that is there is one of another source. Its end may look like this source, so it
     *        is not continued.
     */
    bool otherSourceWrotePartialFile() const
    {
        return turn_ && turn_->otherSourceWrote();
    }

    /**
     * @brief Called whenever the operation opened its partial file.
     */
    void writesPartialFile()
    {
        if (turn_)
            turn_->writes();
    }

    /**
     * @brief Whether and when a transfer may replace its destination.
     */
    struct ReplaceRule
    {
        bool mayReplace{false};
        /** @brief What the destination has to hold still, see ComparedStateCheck. */
        std::optional<SharedData::ComparedState> expected{};
        /** @brief Only the file of a transfer that this one waited for may be replaced. */
        bool onlyAwaited{false};

        /**
         * @brief @p error of a ComparedStateCheck with this rule, in the words of a transfer that may not replace.
         */
        Error explain(Error error) const;
    };

    /**
     * @brief The rule for a transfer with these options. One that may not replace gets the file it waited for, see
     *        FileLine::overwritesAwaited.
     */
    ReplaceRule
    replaceRuleFor(bool mayOverwrite, std::optional<SharedData::ComparedState> const& comparedDestination) const;

    /**
     * @brief Lets the next one write, the destination has the file of this operation.
     * @param stateNow Tells what that file looks like. Only called when another transfer has to know.
     */
    template <typename StateFunctionT>
    void leaveArrived(StateFunctionT const& stateNow)
    {
        const auto turn = std::exchange(turn_, nullptr);
        if (turn && !turn->leaveUnnoticed())
            turn->arrived(stateNow());
    }

    /**
     * @brief Takes the turn away. An operation that failed keeps its place for turnsForLater(): a lost connection
     *        makes it fail before the queue asks what is left of it.
     */
    std::shared_ptr<WrittenFiles::Turn> giveUpTurn()
    {
        if (turn_ && state_ == OperationState::Failed)
            stoppedTurn_ = turn_->successor();
        return std::exchange(turn_, nullptr);
    }

    /**
     * @brief Lets the next one write.
     */
    void leaveLine()
    {
        std::ignore = giveUpTurn();
    }

    /**
     * @brief Lets the next one write once everything queued on the strand of @p fileSystem ran, such as the removal of
     *        a partial file.
     */
    void leaveLineBehindStrand(std::weak_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem)
    {
        auto turn = giveUpTurn();
        if (!turn || !turn->hasCome())
            return;
        // A strand that refuses the task drops it, which leaves the line too.
        if (const auto session = openSession(fileSystem); session)
            session->perform([turn = std::move(turn)]() {});
    }

    void enterState(OperationState newState)
    {
        state_ = newState;
    }

    /**
     * @brief The operation completed, failed or was canceled.
     */
    bool hasEnded() const noexcept
    {
        return state_ >= OperationState::Completed;
    }

    /**
     * @brief The file system behind @p fileSystem for one work step, none once its channel was closed or is closing.
     *        Operations hold their file system weakly and lock it per step, so a closed channel ends them instead of
     *        leaving them a dangling file system. Keeps the type an operation holds, which may be a protocol's own.
     */
    template <std::derived_from<RemoteIo::IRemoteFileSystem> FileSystemT>
    static std::shared_ptr<FileSystemT> openSession(std::weak_ptr<FileSystemT> const& fileSystem)
    {
        auto locked = fileSystem.lock();
        if (!locked || !locked->strand() || locked->strand()->isFinalized())
            return nullptr;
        return locked;
    }

    /**
     * @brief The processing strand of @p fileSystem, none once its channel was closed or is closing. It stays valid
     *        until the channel is closed, which happens on the queue's strand.
     */
    static RemoteIo::ProcessingStrand* strandOf(std::weak_ptr<RemoteIo::IRemoteFileSystem> const& fileSystem)
    {
        const auto locked = openSession(fileSystem);
        return locked ? locked->strand() : nullptr;
    }

    /**
     * @brief The error of an operation whose SFTP channel was closed before it ended.
     */
    static Error channelClosedError()
    {
        return Error{.type = ErrorType::ChannelClosed, .extraInfo = "The SFTP channel was closed"};
    }

    /**
     * @brief Waits until every task queued on @p strand so far has run, so none of them outlives the operation that
     *        queued it. Returns at once on the processing thread itself and on a finalized strand.
     */
    static void waitForStrandTasks(RemoteIo::ProcessingStrand* strand)
    {
        if (strand && !strand->withinProcessingThread())
            strand->pushPromiseTask([]() {}).wait();
    }

    /**
     * @brief Waits until the server confirmed the transfer through @p stream, then closes it. A transfer it fails for
     *        must not be used, even when every byte moved.
     */
    static std::expected<void, Error> finishTransferInStrand(std::weak_ptr<RemoteIo::IRemoteFileStream> const& stream)
    {
        const auto locked = stream.lock();
        if (!locked)
            return std::unexpected(Error{.type = ErrorType::FileStreamExpired});
        const auto finished = locked->finishInStrand();
        locked->closeInStrand();
        if (!finished)
            return std::unexpected(Error{.type = ErrorType::SftpError, .remoteError = finished.error()});
        return {};
    }

    /**
     * @brief The error of an async transfer that ended without completing.
     */
    static Error asyncTransferError(RemoteIo::AsyncTransferContext const& context)
    {
        if (auto error = context.error(); error.has_value())
            return Error{.type = ErrorType::SftpError, .remoteError = std::move(error)};
        return Error{.type = ErrorType::SftpError, .extraInfo = "The transfer ended before it completed"};
    }

  protected:
    OperationState state_{OperationState::NotStarted};
    std::optional<Error> error_{std::nullopt};
    /** @brief Set by the queue before the first work step, see setWake. */
    std::function<void()> wake_{};
    /** @brief Set by the queue before the first work step, see setWakeAt. */
    std::function<void(std::chrono::steady_clock::time_point)> wakeAt_{};

  private:
    FileLine fileLine_{};
    /** @brief The place in the line for the destination, none without a list and after the end. */
    std::shared_ptr<WrittenFiles::Turn> turn_{};
    bool hasClaimed_{false};
    bool hasBegun_{false};
    std::shared_ptr<PathClaims::Claim> claim_{};
    /** @brief The successor of the turn of an operation that failed, see giveUpTurn(). */
    std::shared_ptr<WrittenFiles::Turn> stoppedTurn_{};
    /** @brief The turn of this operation at the transfer rate limit, see permittedContent. */
    std::optional<RemoteIo::TransferThrottle> contentThrottle_{};
    /** @brief Set by the wake of the latest wakingOpen, from any thread. */
    std::shared_ptr<std::atomic_bool> connectionFreed_{};
    /** @brief The latest wakingOpen failed with Busy, see awaitConnection. */
    bool awaitsConnection_{false};
};