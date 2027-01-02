#pragma once

#include <backend/sftp/operation.hpp>
#include <backend/sftp/scan_walkers.hpp>
#include <remote_io/remote_file_system.hpp>
#include <nui/utility/move_detector.hpp>
#include <shared_data/ignore_rules.hpp>
#include <shared_data/sync/scan_node.hpp>
#include <shared_data/sync/tree_directory_walker.hpp>
#include <utility/directory_traversal.hpp>
#include <paths/paths.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <cstddef>
#include <cstdint>

class ScanOperation : public Operation
{
  public:
    /**
     * @brief Ignore files are applied up to their last whole line within this size, no real one comes near it.
     */
    static constexpr std::size_t maximumIgnoreFileSize = 1024u * 1024u;

    struct ScanOperationOptions
    {
        std::function<void(std::uint64_t totalBytes, std::uint64_t currentIndex, std::uint64_t totalScanned)>
            progressCallback = [](auto, auto, auto) {};
        Paths::RemotePath remotePath{};
        std::chrono::seconds futureTimeout{5};
        bool respectIgnoreFiles{false};
        /// When false, only the root directory is listed; subdirectories are not descended into.
        bool recursive{true};
        /// When true, entries whose filename starts with '.' are skipped during scan.
        bool ignoreHidden{false};
        /// When true, the operation builds a sorted @ref SharedData::Sync::ScanNode tree
        /// instead of a flat entry vector.  Only one shape is active at a time; use
        /// @ref ejectScanTree() in that case and @ref ejectEntries() otherwise.
        bool buildTree{false};
        /** @brief Tree mode only: names ending in one of these, the temp files of transfers, stay excluded. */
        std::vector<std::string> excludedSuffixes{};
        /** @brief Without it a symlink comes without its target, which saves the calls to look it up. */
        bool resolveLinks{true};
        /**
         * @brief Flat mode only: a directory below the root that vanished or denies listing is left without content,
         *        see @ref unlistedDirectories, instead of failing the scan.
         */
        bool skipUnreadable{false};
    };

    RemoteIo::ProcessingStrand* strand() const override;

    // work() here still waits on futures of the file system's strand; running it inside
    // the queue's batched strand umbrella would self-deadlock. Opt out of batching until
    // this op is converted to the *InStrand style.
    bool usesStrand() const noexcept override
    {
        return false;
    }

    ScanOperation(std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem, ScanOperationOptions options);
    ~ScanOperation() override;
    ScanOperation(ScanOperation const&) = delete;
    ScanOperation(ScanOperation&&) = delete;
    ScanOperation& operator=(ScanOperation const&) = delete;
    ScanOperation& operator=(ScanOperation&&) = delete;

    std::expected<WorkStatus, Error> work() override;

    SharedData::OperationType type() const override
    {
        return SharedData::OperationType::Scan;
    }

    bool isBarrier() const noexcept override
    {
        return true;
    }

    int parallelWorkDoable(int) const noexcept override
    {
        return 1;
    }

    Paths::RemotePath const& remotePath() const
    {
        return remotePath_;
    }

    std::expected<void, Error> cancel(bool adoptCancelState) override;

    auto withWalkerDo(auto&& fn)
    {
        return ScanWalkers::withFlatWalkerDo(*this, walker_, std::forward<decltype(fn)>(fn));
    }

    /**
     * @brief Variant of @ref withWalkerDo that drives a sorted ScanNode tree walker.
     *        Only call when @ref ScanOperationOptions::buildTree was set.
     */
    auto withTreeWalkerDo(auto&& fn)
    {
        return ScanWalkers::withTreeWalkerDo(
            *this, walker_, recursive_, /*requireLocalNames=*/true, excludedSuffixes_, std::forward<decltype(fn)>(fn)
        );
    }

    /**
     * @brief Eject the scanned directory entries. Careful!: The internal list is moved out.
     *        Only valid when @ref buildsTree() is false.
     */
    std::vector<SharedData::DirectoryEntry> ejectEntries()
    {
        return withWalkerDo(
            [](auto& walker)
            {
                return std::move(walker).ejectEntries();
            }
        );
    }

    /**
     * @brief Full paths of listed entries whose name is not a valid path segment, for display. Flat scans only,
     *        the tree of a sync scan keeps them as invalid name nodes.
     */
    std::vector<std::string> rejectedPaths()
    {
        return withWalkerDo(
            [this](auto& walker)
            {
                return ScanWalkers::rejectedPaths(walker, remotePath_.value());
            }
        );
    }

    /**
     * @brief The directories whose content is missing, see ScanOperationOptions::skipUnreadable.
     */
    std::vector<std::pair<Paths::RemotePath, Error>> const& unlistedDirectories() const noexcept
    {
        return unlistedDirectories_;
    }

    /**
     * @brief Eject the scanned node tree. Only valid when @ref buildsTree() is true.
     */
    SharedData::Sync::ScanNode ejectScanTree()
    {
        return withTreeWalkerDo(
            [](auto& walker)
            {
                return std::move(walker).ejectTree();
            }
        );
    }

    bool buildsTree() const noexcept
    {
        return buildTree_;
    }

    std::uint64_t totalBytes() const;

    /**
     * @brief The scanned entries are going to be deleted: each directory, the root included, gets a
     *        RemoteIo::RemoveBeforeDescent before it is listed. One that this removed or that must not be entered
     *        stays in the result without content, so nothing behind a link is deleted.
     */
    void scanForDelete()
    {
        forDelete_ = true;
    }

    /**
     * @brief Lists the directory at @p relative below the scanned root.
     */
    std::expected<std::vector<SharedData::DirectoryEntry>, Error> scanner(Paths::RelativePath const& relative);

  private:
    /**
     * @brief Whether the content of the directory @p path may be listed for a delete.
     */
    std::expected<bool, Error>
    mayDescendForDelete(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path);

    std::weak_ptr<RemoteIo::IRemoteFileSystem> fileSystem_;
    Paths::RemotePath remotePath_;
    std::function<void(std::uint64_t totalBytes, std::uint64_t currentIndex, std::uint64_t totalScanned)>
        progressCallback_;
    std::chrono::seconds futureTimeout_;
    bool respectIgnoreFiles_;
    bool recursive_;
    bool ignoreHidden_;
    bool buildTree_;
    std::vector<std::string> excludedSuffixes_;
    bool resolveLinks_;
    bool skipUnreadable_;
    std::vector<std::pair<Paths::RemotePath, Error>> unlistedDirectories_{};
    bool rootScanned_{false};
    bool forDelete_{false};
    SharedData::IgnoreMatcher ignoreMatcher_;
    std::unique_ptr<Utility::BaseDirectoryWalker> walker_;
};