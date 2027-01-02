#pragma once

#include <backend/sftp/operation.hpp>
#include <paths/local_path.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <utility/hard_link.hpp>
#include <utility/link_copy.hpp>
#include <utility/link_safe_remove.hpp>
#include <utility/no_follow_tree_walk.hpp>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/**
 * @brief Copies or moves local items in the LocalOperationQueue, a work step at a time, so it can be held and
 *        canceled and shows progress. Links and junctions are copied as links and never followed.
 *
 * A move renames each item first, merges into an existing directory by renaming its items, and copies only what cannot
 * be renamed, across file systems, then removes the source unless something of it could not be moved. What it copied is
 * on the disk by then and is looked at once more. What changed or was added meanwhile stays. A copy onto its own source
 * duplicates the item next to itself under a free name. A file is written to a hidden sibling and renamed over its
 * destination once complete, so a failed copy never leaves a half written file in place of an existing one.
 */
class LocalCopyOperation : public Operation
{
  public:
    struct Progress
    {
        /** @brief The item handled last. */
        std::string currentItem{};
        std::uint64_t entriesDone{0};
        std::uint64_t entriesTotal{0};
        std::uint64_t bytesDone{0};
        std::uint64_t bytesTotal{0};
        /** @brief The file being copied, unset between files. */
        std::optional<std::string> currentFile{};
        std::uint64_t fileBytesDone{0};
        std::uint64_t fileBytesTotal{0};
        /** @brief Told once by a cancel, see SharedData::BulkProgress::isWhatArrived. */
        bool isWhatArrived{false};
    };

    struct LocalCopyOperationOptions
    {
        /** @brief Called at most every @ref progressInterval and once more when the copy ends. */
        std::function<void(Progress const&)> progress = [](Progress const&) {};
        /** @brief The bytes and entries counted before the copy starts, at most every @ref progressInterval. */
        std::function<void(std::uint64_t bytes, std::uint64_t entries)> scanProgress = [](auto, auto) {};
        std::vector<SharedData::LocalCopyEntry> entries{};
        bool move{false};
        /** @brief How long one work step runs before it hands back to the queue. */
        std::chrono::milliseconds stepBudget{20};
        std::chrono::milliseconds progressInterval{100};
        /** @brief How long a cancel counts what was renamed. */
        std::chrono::milliseconds cancelBudget{250};
        std::size_t chunkSize{1024u * 1024u};
    };

    /** @brief At most this many failed items are listed, the others are only counted and logged. */
    constexpr static std::size_t maximumListedFailures = 1000;

    /**
     * @brief The first name next to @p source that is free: "name (copy).ext", then "name (copy 2).ext" and on.
     *        Unset when none of the tried names is free or the check fails.
     */
    static std::optional<std::filesystem::path> freeCopyName(std::filesystem::path const& source);

    /**
     * @brief True when @p path is @p directory or lies below it, compared lexically.
     */
    static bool isSameOrBelow(std::filesystem::path const& path, std::filesystem::path const& directory);

    explicit LocalCopyOperation(LocalCopyOperationOptions options);
    ~LocalCopyOperation() override;
    LocalCopyOperation(LocalCopyOperation const&) = delete;
    LocalCopyOperation(LocalCopyOperation&&) = delete;
    LocalCopyOperation& operator=(LocalCopyOperation const&) = delete;
    LocalCopyOperation& operator=(LocalCopyOperation&&) = delete;

    RemoteIo::ProcessingStrand* strand() const override
    {
        return nullptr;
    }

    bool usesStrand() const noexcept override
    {
        return false;
    }

    SharedData::OperationType type() const override
    {
        return options_.move ? SharedData::OperationType::LocalMove : SharedData::OperationType::LocalCopy;
    }

    bool isBarrier() const noexcept override
    {
        return false;
    }

    int parallelWorkDoable(int) const noexcept override
    {
        return 1;
    }

    PathClaims::Uses uses() const override;

    /**
     * @brief Works until the step budget is used. Completes when some items could not be copied, those are listed in
     *        @ref getFailed, and fails only when nothing arrived.
     */
    std::expected<WorkStatus, Error> work() override;
    std::expected<void, Error> cancel(bool adoptCancelState) override;

    std::vector<std::pair<std::string, Error>> const& getFailed() const noexcept
    {
        return failedEntries_;
    }

    SharedData::EntryCount entryCount() const noexcept;

  private:
    enum class Phase
    {
        Prepare,
        Scan,
        Copy,
        RemoveSource,
        Done
    };

    struct PreparedEntry
    {
        std::filesystem::path source{};
        std::filesystem::path destination{};
        Utility::NoFollowKind kind{Utility::NoFollowKind::Missing};
        bool mayOverwrite{false};
        /** @brief Known not to be moved by a rename. */
        bool onOtherVolume{false};
        /** @brief Renamed, failed or nothing to do: neither scanned nor copied. */
        bool settled{false};
        std::uint64_t entries{0};
        std::uint64_t bytes{0};
    };

    /**
     * @brief Where items were put, by their lookalike key. In the frame of a directory these are names in it.
     */
    using Places = std::unordered_multimap<std::string, std::filesystem::path>;

    /** @brief The names in a directory at some time. */
    struct Listing
    {
        std::filesystem::path directory{};
        std::unordered_set<std::filesystem::path::string_type> names{};
    };

    /** @brief A source as it was right before it was copied. */
    struct CopiedSource
    {
        Utility::NoFollowKind kind{Utility::NoFollowKind::Missing};
        std::uint64_t size{0};
        std::filesystem::file_time_type modified{};
        std::filesystem::path linkTarget{};
        /**
         * @brief Only where the copy replaces something. That may be the source itself under another name, which then
         *        leads to the copy. Some file systems give the same item another number later, it is kept there.
         */
        std::optional<Utility::ItemIdentity> identity{};

        bool operator==(CopiedSource const&) const = default;
    };

    struct DirectoryFrame
    {
        std::filesystem::path source;
        std::filesystem::path destination;
        std::filesystem::directory_iterator iterator;
        /** @brief The destination did not exist before, it takes the permissions of the source. */
        bool created;
        /** @brief Something was copied into the destination, not only renamed. */
        bool holdsCopies{false};
        Places places{};
        Listing listing{};
    };

    struct FileCopy
    {
        std::filesystem::path source{};
        std::filesystem::path destination{};
        std::filesystem::path partial{};
        /** @brief Something that is at the destination by the end may be replaced. */
        bool mayReplace{false};
        std::ifstream input{};
        std::ofstream output{};
        std::uint64_t copied{0};
        std::uint64_t total{0};
        /** @brief Not yet known to be on the disk. */
        std::uint64_t unflushed{0};
    };

    bool workPrepare(std::chrono::steady_clock::time_point deadline);
    bool workScan(std::chrono::steady_clock::time_point deadline);
    bool workCopy(std::chrono::steady_clock::time_point deadline);
    bool workRemoveSource(std::chrono::steady_clock::time_point deadline);

    void prepare(SharedData::LocalCopyEntry const& entry);
    void startEntryCopy();
    void finishEntryCopy();

    /**
     * @brief Copies the item @p source of @p kind to @p destination: a link as a link, a directory by entering it, a
     *        regular file by starting @ref file_.
     * @param replace An existing destination may be replaced or merged with.
     */
    void copyItem(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        Utility::NoFollowKind kind,
        bool replace
    );
    /**
     * @brief Renames @p source to @p destination, where something of @p destinationKind is that may be replaced.
     */
    static std::expected<void, Utility::ReplaceError> renameOver(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        Utility::NoFollowKind destinationKind
    );
    /**
     * @brief Moves the item @p source of @p kind within a merged directory by renaming it, unless a directory waits
     *        at @p destination to be merged with.
     * @return False when the item must be copied instead, true also when it was refused.
     */
    bool renameItem(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        Utility::NoFollowKind kind
    );
    /**
     * @brief Lists @p source as failed when the file system takes @p destination and one of @p places for the same, as
     *        where it ignores case. It would replace what this operation put there.
     * @return Whether it did.
     */
    bool meetsEarlierItem(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        Places const& places,
        Listing& listing
    );
    /**
     * @brief Whether the file system takes @p path and @p other for one entry.
     * @param listing Renewed when it does not tell.
     */
    static bool isSameEntry(std::filesystem::path const& path, std::filesystem::path const& other, Listing& listing);
    static std::expected<CopiedSource, std::error_code>
    inspectSource(std::filesystem::path const& source, Utility::NoFollowKind kind, bool withIdentity);
    /**
     * @brief For a move, remembers @p source as it is now, before it is copied.
     * @param replaces Whether the copy replaces a file or link.
     */
    void rememberSource(std::filesystem::path const& source, Utility::NoFollowKind kind, bool replaces);
    /**
     * @brief Whether @p source was copied, is still the same and its copy is there. Lists it as failed otherwise.
     */
    bool mayRemoveSource(std::filesystem::path const& source, Utility::NoFollowKind kind);
    /**
     * @brief Lists @p source as failed when it is a link to what is at @p destination, which it would replace.
     * @return Whether it did.
     */
    bool refusesLink(
        std::filesystem::path const& source,
        Utility::NoFollowKind kind,
        std::filesystem::path const& destination,
        Utility::NoFollowKind destinationKind
    );
    /**
     * @brief Lists @p source as failed when it is still there after it was renamed to @p destination, where something
     *        was: both are names of one file, a rename does nothing then.
     * @return Whether it is.
     */
    bool leftItsName(std::filesystem::path const& source, std::filesystem::path const& destination);
    /**
     * @brief Lists the entry @p source, which is no directory, as failed when it is what it would replace at
     *        @p destination: its directory has two names, which differ even in their device. After its copy replaced
     *        it, a move would remove the only one left.
     * @return Whether it is.
     */
    bool replacesItself(std::filesystem::path const& source, std::filesystem::path const& destination);
    /**
     * @brief Where the current entry puts what is at @p source below it.
     */
    std::filesystem::path destinationOf(std::filesystem::path const& source) const;
    /**
     * @brief Something was copied into the directory that is worked on, or into the one of the entry itself.
     */
    void noteCopied();
    /**
     * @brief For a move, waits until the entries of @p directory are on the disk. Lists it as failed otherwise.
     */
    void flushDirectory(std::filesystem::path const& directory);
    /**
     * @brief Waits until what was written of the current file is on the disk. Gives the file up otherwise.
     * @return Whether it is, or its file system cannot tell.
     */
    bool flushFile();
    void startFile(std::filesystem::path const& source, std::filesystem::path const& destination, bool mayReplace);
    bool continueFile(std::chrono::steady_clock::time_point deadline);
    void finishFile();
    void discardFile();
    void leaveDirectory();

    void recordFailure(std::filesystem::path const& path, Error error);
    /**
     * @brief Lists @p source as failed with @p type, it could not take the place of @p destination.
     */
    void recordNotReplaced(
        std::filesystem::path const& source,
        std::filesystem::path const& destination,
        ErrorType type,
        Utility::ReplaceError const& error
    );
    void recordFailure(std::filesystem::path const& path, ErrorType type, std::error_code const& error);
    /**
     * @brief Counts what is in the directories that were renamed as a whole, as the scan did.
     * @return True once all are counted.
     */
    bool countRenamed(std::chrono::steady_clock::time_point deadline);
    void reportProgress(bool final);
    Progress currentProgress() const;
    /**
     * @brief How many of the asked for items the scan has not counted yet. What is below them is not known.
     */
    std::uint64_t entriesLeftToScan() const;

  private:
    LocalCopyOperationOptions options_;
    Phase phase_{Phase::Prepare};
    std::vector<PreparedEntry> prepared_{};
    std::size_t entryIndex_{0};
    std::vector<DirectoryFrame> directories_{};
    /** @brief Of the entries themselves. */
    Places places_{};
    Listing listing_{};
    /** @brief Of the current entry of a move. */
    std::unordered_map<std::filesystem::path::string_type, std::expected<CopiedSource, std::error_code>>
        copiedSources_{};
    std::optional<FileCopy> file_{};
    std::vector<char> buffer_{};
    std::optional<Utility::NoFollowTreeWalk> walk_{};
    /** @brief Something of the current entry could not be copied, so a move keeps its source. */
    bool entryHadFailure_{false};
    /** @brief The current entry itself was copied, not only things below it. */
    bool entryWasCopied_{false};
    bool walkingEntry_{false};
    std::vector<std::pair<std::string, Error>> failedEntries_{};
    std::size_t failureCount_{0};
    std::uint64_t countedEntries_{0};
    std::uint64_t countedBytes_{0};
    std::uint64_t entriesDone_{0};
    /** @brief The entries that arrived and failed later on, most could not be removed from where they were. */
    std::uint64_t entriesFailedLater_{0};
    /** @brief Those of @ref entriesDone_ that are directories which were there before. */
    std::uint64_t entriesMerged_{0};
    /** @brief Where they are now. Each is only one of @ref entriesDone_. */
    std::vector<std::filesystem::path> renamedDirectories_{};
    std::uint64_t bytesDone_{0};
    std::string lastItem_{};
    std::chrono::steady_clock::time_point lastProgress_{};
};
