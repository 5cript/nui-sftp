#pragma once

#include <backend/sftp/bulk_transfer_operation.hpp>
#include <backend/sftp/operation.hpp>
#include <backend/sftp/remote_entry_lookup.hpp>
#include <backend/sftp/scan_operation.hpp>
#include <backend/sftp/scan_phase.hpp>
#include <backend/sftp/transfer_rate.hpp>
#include <paths/remote_path.hpp>
#include <remote_io/remote_file_system.hpp>
#include <shared_data/directory_entry.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_operations/remote_copy_request.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

/**
 * @brief Copies or moves items from one place on a server to another without their content passing through this
 *        computer. A copy needs Capabilities::serverSideCopy. Links are copied as links and never followed.
 *
 *        Everything is scanned before anything is copied. A copy onto its own source duplicates the item next to itself
 *        under a free name. A file is copied to a temporary name and moved over its destination once complete, so
 *        neither a failure nor a cancel leaves half a file in place of a whole one. An item that fails is listed and
 *        the others go on, a lost connection fails the operation.
 *
 *        A move renames. A directory that is merged with an existing one is gone through, everything in it is renamed.
 *        What the server cannot rename, as between two of its file systems, is copied. Those sources are removed at the
 *        end, and only when all of the entry they belong to has arrived.
 *        The root, the home directory and what it lies in are not moved.
 */
class RemoteCopyOperation : public Operation
{
  public:
    struct RemoteCopyOperationOptions
    {
        /** @brief Called at most every @ref progressInterval and once more at the end. */
        BulkProgressCallback progress = [](SharedData::BulkProgress const&) {};
        /** @brief The bytes and entries counted before the copy starts, at most every @ref progressInterval. */
        std::function<void(std::uint64_t bytes, std::uint64_t entries)> scanProgress = [](auto, auto) {};
        std::vector<SharedData::RemoteCopyEntry> entries{};
        bool move{false};
        /** @brief The end of the temporary names, by which a sync knows them. */
        std::string temporarySuffix{".filepart"};
        /** @brief After this long a work step starts no further call to the server. */
        std::chrono::milliseconds stepBudget{20};
        std::chrono::milliseconds progressInterval{100};
        std::chrono::milliseconds futureTimeout{5000};
    };

    /** @brief How many files the file system is given at once, so that it never waits for the next one. */
    static constexpr std::size_t maximumCopiesGiven = 128u;
    /** @brief At most this many failed items are listed, the others are only counted. */
    static constexpr std::size_t maximumListedFailures = 1000u;
    /** @brief How often a file is given to the server that ends its copy channel before the file had its turn. */
    static constexpr int maximumAttempts = 3;

    /**
     * @brief The name of a duplicate next to the item @p name: "name (copy).ext", then "name (copy 2).ext" and on.
     */
    static std::string duplicateName(std::string_view name, bool isDirectory, int number);

    RemoteCopyOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, RemoteCopyOperationOptions options);
    ~RemoteCopyOperation() override;
    RemoteCopyOperation(RemoteCopyOperation const&) = delete;
    RemoteCopyOperation(RemoteCopyOperation&&) = delete;
    RemoteCopyOperation& operator=(RemoteCopyOperation const&) = delete;
    RemoteCopyOperation& operator=(RemoteCopyOperation&&) = delete;

    RemoteIo::ProcessingStrand* strand() const override;

    /** @brief The scan waits for the processing thread, so it does not run there. */
    bool usesStrand() const noexcept override
    {
        return !scanPhase_;
    }

    SharedData::OperationType type() const override
    {
        return options_.move ? SharedData::OperationType::RemoteMove : SharedData::OperationType::RemoteCopy;
    }

    bool isBarrier() const noexcept override
    {
        return scanPhase_ != nullptr;
    }

    int parallelWorkDoable(int) const noexcept override
    {
        return 1;
    }

    /**
     * @brief Whether every file that is left waits for another transfer to its destination. While only some do, the
     *        others go on.
     */
    bool waitsForFile() const override;
    std::string awaitedSource() const override;
    void pause(bool doPause) override;
    PathClaims::Uses uses() const override;

    /**
     * @brief One step from any thread but the processing thread. Completes when some items could not be copied, see
     *        @ref getFailed, and fails only when nothing was.
     */
    std::expected<WorkStatus, Error> work() override;
    std::expected<WorkStatus, Error> workInStrand() override;
    /**
     * @brief What is complete stays. The server removes the unfinished files some time later.
     */
    std::expected<void, Error> cancel(bool adoptCancelState) override;
    /**
     * @brief The unfinished files of the copies that were under way. Their names are random, so nobody else has them,
     *        and every source is still there.
     */
    KeptPartialFiles partialFilesAfterLoss() const override;

    /**
     * @brief The items that were not copied and why.
     */
    std::vector<std::pair<std::string, Error>> const& getFailed() const noexcept
    {
        return failedEntries_;
    }

    SharedData::EntryCount entryCount() const noexcept
    {
        return {.arrived = entriesDone_ - sourcesLeft_, .total = entriesTotal_};
    }

  private:
    enum class Phase
    {
        Prepare,
        Copy,
        /** @brief The new directories get the permissions of their sources, which may forbid to write there. */
        DirectoryPermissions,
        /** @brief Only a move: what was copied, and the directories whose content is gone. */
        RemoveSources,
        Done,
    };

    /** @brief What became of an entry. */
    enum class EntryState : std::uint8_t
    {
        Pending,
        /** @brief A new directory. */
        Created,
        /** @brief The directory existed. */
        Merged,
        /** @brief Anything but a directory, its source is still there. */
        Copied,
        /** @brief Renamed, a directory with everything in it. */
        Moved,
        Unavailable,
    };

    struct EntryOutcome
    {
        EntryState state{EntryState::Pending};
        /** @brief The server gives what is created in it the group of the directory, and new directories this bit. */
        bool handsOnGroup{false};
        /** @brief The scan found nothing in it. */
        bool isEmpty{true};
        /** @brief Something in it is still at its source. */
        bool keepsContent{false};
        /** @brief What is in it cannot be renamed to its destination, it is on another file system. */
        bool isElsewhere{false};
        /** @brief Fails when the directory and its destination are one and the same, once asked. */
        std::optional<std::expected<void, Error>> isNotItsDestination{};
    };

    /** @brief A free name next to an item that is copied onto itself, see @ref duplicateName. */
    struct Duplicate
    {
        Paths::RemotePath path{};
        int number{0};
    };

    /**
     * @brief One of the entries with everything below it.
     */
    struct Tree
    {
        Paths::RemotePath source{};
        Paths::RemotePath destination{};
        bool mayOverwrite{false};
        /** @brief The item itself first, a directory comes before its content. Empty when there is nothing to copy. */
        std::vector<SharedData::DirectoryEntry> entries{};
        /** @brief By the index of the entry. */
        std::vector<EntryOutcome> outcomes{};
        /** @brief What the scan could not read. It is no failure when a directory above it is renamed. */
        std::vector<std::pair<std::string, Error>> unread{};
        /**
         * @brief Entries whose name differs from earlier ones in the same directory only in a way that some file
         * systems ignore, with those.
         */
        std::unordered_map<std::size_t, std::vector<std::size_t>> lookalikes{};
        /** @brief Known once everything is copied: nothing of it failed. */
        bool isComplete{false};
        /** @brief Set for a copy onto itself. */
        std::optional<int> duplicateNumber{};
    };

    struct Item
    {
        std::size_t treeIndex{0u};
        std::size_t entryIndex{0u};
        Paths::RemotePath source{};
        Paths::RemotePath destination{};
        /** @brief Its place among all entries, for the progress. */
        std::uint64_t number{0u};
        /** @brief Anything but a file or a link can only be renamed. */
        SharedData::FileType type{SharedData::FileType::Regular};
        bool mayReplace{false};
        std::uint64_t size{0u};
        std::filesystem::perms permissions{};
        std::uint64_t modificationTime{0u};
        std::shared_ptr<WrittenFiles::Turn> turn{};
        Paths::RemotePath temporary{};
        /** @brief The server has no step to replace a file, so the operation moves the copy into place. */
        bool movedHere{false};
        std::shared_ptr<RemoteIo::CopyContext> context{};
        int attempts{0};
        /** @brief Set for a copy onto itself, which takes the next name instead of failing at a taken one. */
        std::optional<int> duplicateNumber{};
    };

    std::expected<WorkStatus, Error> step(RemoteIo::IRemoteFileSystem& fileSystem);
    void prepare(RemoteIo::IRemoteFileSystem& fileSystem, SharedData::RemoteCopyEntry const& entry);
    /**
     * @brief The path of @p path once links in the directory it lies in are resolved, not the item itself.
     */
    std::expected<Paths::RemotePath, Error>
    canonicalPath(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path);
    /**
     * @brief Why @p source may not leave its place, @p canonicalSource without links above it.
     */
    std::optional<Error> refusalToMove(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& canonicalSource
    );
    /**
     * @brief Renames the directory @p source when nothing is at @p destination. Fails when something is there that it
     *        may not be merged with.
     * @return Whether it was renamed. Otherwise it is merged or on another file system, and its content has to be gone
     *         through.
     */
    std::expected<bool, Error> renameDirectory(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination,
        bool mayMerge
    );
    /**
     * @brief Renames the item, which may not replace anything.
     */
    std::expected<bool, Error> renameToFreePlace(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item);
    /**
     * @return Whether it was renamed. Otherwise it has to be copied.
     */
    std::expected<bool, Error> renameItem(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item);
    /**
     * @brief Looks from the name with @p firstNumber on.
     */
    std::expected<Duplicate, Error> freeDuplicate(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        bool isDirectory,
        int firstNumber
    );
    void scanTrees();
    void finishPreparing();

    /**
     * @brief Handles the files the server is done with until the step took long enough.
     * @return Whether there were any.
     */
    bool collectFinished(RemoteIo::IRemoteFileSystem& fileSystem, std::chrono::steady_clock::time_point deadline);
    void finishItem(RemoteIo::IRemoteFileSystem& fileSystem, Item item);
    /**
     * @brief Starts the files that waited for another transfer and may write now, until the step took long enough.
     * @return Whether there were any.
     */
    bool startAwaited(RemoteIo::IRemoteFileSystem& fileSystem, std::chrono::steady_clock::time_point deadline);
    /**
     * @brief Goes on with the next entries until the server has enough to do or the step took long enough.
     * @return Whether there were any.
     */
    bool startNext(RemoteIo::IRemoteFileSystem& fileSystem, std::chrono::steady_clock::time_point deadline);
    void copyEntry(RemoteIo::IRemoteFileSystem& fileSystem, Tree& tree, std::size_t index);
    void copyDirectory(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Tree& tree,
        std::size_t index,
        Paths::RemotePath const& source,
        Paths::RemotePath destination
    );
    std::expected<EntryOutcome, Error> createDirectory(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& destination,
        std::filesystem::perms permissions,
        bool mayMerge,
        bool inheritsGroup
    );
    /**
     * @brief Lines up for the destination and starts @p item, or puts it aside until its turn comes.
     */
    void lineUp(RemoteIo::IRemoteFileSystem& fileSystem, Item item);
    void start(RemoteIo::IRemoteFileSystem& fileSystem, Item item);
    void startFile(RemoteIo::IRemoteFileSystem& fileSystem, Item item);
    /**
     * @brief Lists @p item as failed, or starts it again under the next name when it is a duplicate whose name is
     * taken.
     */
    void failItem(RemoteIo::IRemoteFileSystem& fileSystem, Item item, Error error);
    void copyUnderNextName(RemoteIo::IRemoteFileSystem& fileSystem, Item item);
    std::expected<void, Error> copyLink(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item);
    /**
     * @brief Why the link @p item with the content @p target may not replace @p existing.
     */
    std::optional<Error> refusalToReplace(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Item const& item,
        std::string const& target,
        RemoteIo::FileInformation const& existing
    );
    /**
     * @brief Whether @p existing, which the link @p item would replace, is what the link leads to, maybe by further
     *        links.
     */
    bool leadsToDestination(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Item const& item,
        std::string const& target,
        RemoteIo::FileInformation const& existing
    );
    /**
     * @brief The item is at its destination, the next transfer may write there.
     */
    void arrive(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item, EntryState state = EntryState::Copied);
    std::expected<void, Error> moveIntoPlace(RemoteIo::IRemoteFileSystem& fileSystem, Item const& item);
    /**
     * @return Whether every directory has its permissions.
     */
    bool
    setDirectoryPermissions(RemoteIo::IRemoteFileSystem& fileSystem, std::chrono::steady_clock::time_point deadline);
    /**
     * @brief Turns to the sources of the tree @p treeIndex, all of them left.
     */
    void beginRemoving(std::size_t treeIndex);
    /**
     * @brief Goes through the entries from the last to the first, so that a directory comes after its content.
     * @return Whether it is through.
     */
    bool removeSources(RemoteIo::IRemoteFileSystem& fileSystem, std::chrono::steady_clock::time_point deadline);
    void removeSource(RemoteIo::IRemoteFileSystem& fileSystem, Tree& tree, std::size_t index);
    std::expected<void, Error> removeDirectory(
        RemoteIo::IRemoteFileSystem& fileSystem,
        EntryOutcome const& outcome,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    );
    /**
     * @brief Removes the source of a file or link that was copied. Not when it changed up to now, nor when the copy was
     *        gone or another one when its directory was last listed.
     */
    std::expected<void, Error> removeCopied(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Tree& tree,
        std::size_t index,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    );
    /**
     * @brief Gives @p destination the owner and group of @p source where the server allows it, as another user may have
     *        copied it.
     */
    void keepOwner(
        RemoteIo::IRemoteFileSystem& fileSystem,
        SharedData::DirectoryEntry const& entry,
        SharedData::DirectoryEntry const& copy,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    );
    /**
     * @brief Whether a directory that is created at @p marker for this shows up at @p other as well.
     */
    std::expected<bool, Error>
    showsUpAt(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& marker, Paths::RemotePath const& other);
    /**
     * @brief Fails when the server takes the destinations @p earlier and @p destination for one, as where it ignores
     *        case. The second item would replace the first.
     */
    std::expected<void, Error> requireTwoPlaces(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& earlier,
        Paths::RemotePath const& destination
    );
    /**
     * @brief Whether the directory that @p path and @p other lie in has both, each spelled exactly like that.
     */
    bool areBothListed(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& path,
        Paths::RemotePath const& other
    );
    /**
     * @brief requireTwoPlaces for the entry @p index and those of its tree it looks like.
     */
    std::expected<void, Error>
    requirePlaceOfItsOwn(RemoteIo::IRemoteFileSystem& fileSystem, Tree const& tree, std::size_t index);
    /**
     * @brief Fails when the directories @p source and @p destination are one and the same, mounted at two places. What
     *        replaced something there may have replaced its own source.
     */
    std::expected<void, Error> requireTwoDirectories(
        RemoteIo::IRemoteFileSystem& fileSystem,
        Paths::RemotePath const& source,
        Paths::RemotePath const& destination
    );
    std::expected<WorkStatus, Error> finish();
    /**
     * @param hasFailed The connection may be what failed, the temporary files are remembered for the next one then.
     */
    void cancelCopies(bool hasFailed);
    /**
     * @brief For a cancel, reports what arrived by now and has @ref lateArrivals_ go on from there.
     */
    void reportWhatArrived();

    /** @brief Nothing is left to start. */
    bool startedAll() const;
    /**
     * @param inner Ends the name, some file systems ignore dots and spaces there.
     */
    std::expected<Paths::PathSegment, Error> markerName(std::string_view inner, std::uint64_t number) const;
    Paths::PathSegment temporaryName();
    /**
     * @brief Lists the failure of an item. One that every other item would meet as well ends the operation.
     */
    void recordFailure(std::string const& path, Error error);
    void reportProgress(bool final);
    SharedData::BulkProgress currentProgress() const;
    void reportScanProgress(std::uint64_t bytes, std::uint64_t entries);
    bool isProgressDue(bool final);

    /**
     * @brief Counts the copies the server finished although they were canceled. It outlives the operation.
     */
    class LateArrivals;

    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem_;
    RemoteCopyOperationOptions options_;
    std::shared_ptr<LateArrivals> lateArrivals_;
    /** @brief Tells the temporary names of this operation apart from those of others, also of other programs. */
    std::string token_;
    std::uint64_t temporaryNames_{0u};
    Phase phase_{Phase::Prepare};
    RemoteEntryLookup lookup_{};
    std::unordered_map<std::string, std::expected<Paths::RemotePath, Error>> canonicalDirectories_{};
    /** @brief Asked once for a move. */
    std::optional<std::expected<Paths::RemotePath, RemoteIo::RemoteError>> home_{};
    std::vector<Tree> trees_{};
    /** @brief Where the entries go, by their lookalike key. */
    std::unordered_multimap<std::string, Paths::RemotePath> places_{};
    std::unique_ptr<ScanPhase<ScanOperation>> scanPhase_{};
    /** @brief The trees that are not scanned yet, in the order of the scans. */
    std::deque<std::size_t> unscanned_{};
    std::size_t treeIndex_{0u};
    /**
     * @brief The next entry of the request while preparing, of the tree while copying. How many are left while the
     *        sources are removed.
     */
    std::size_t entryIndex_{0u};
    std::uint64_t entriesSeen_{0u};
    std::vector<Item> copying_{};
    /** @brief They wait for other transfers to their destinations. */
    std::vector<Item> waiting_{};
    /** @brief The temporary files of the items that were cut off by an error, which may not be removable any more. */
    std::vector<Paths::RemotePath> cutOff_{};
    /** @brief A directory comes before those in it. */
    std::vector<std::pair<Paths::RemotePath, std::filesystem::perms>> createdDirectories_{};
    /** @brief The users and groups the server gives nothing to. */
    std::set<std::pair<std::uint32_t, std::uint32_t>> refusedOwners_{};
    std::vector<std::pair<std::string, Error>> failedEntries_{};
    std::size_t failureCount_{0u};
    std::optional<Error> fatalError_{};
    bool paused_{false};
    std::uint64_t entriesTotal_{0u};
    std::uint64_t entriesDone_{0u};
    /** @brief Those of @ref entriesDone_ that are directories which were there before. */
    std::uint64_t entriesMerged_{0u};
    /** @brief The entries that arrived but could not be removed from where they were. */
    std::uint64_t sourcesLeft_{0u};
    std::uint64_t bytesTotal_{0u};
    std::uint64_t bytesDone_{0u};
    TransferRate rate_{};
    std::chrono::steady_clock::time_point lastProgress_{};
};
