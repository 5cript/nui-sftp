#pragma once

#include <shared_data/file_operations/temporary_copy_name.hpp>
#include <shared_data/directory_entry.hpp>
#include <paths/local_path_segment.hpp>
#include <shared_data/sync/scan_node.hpp>
#include <utility/directory_traversal.hpp>
#include <paths/relative_path.hpp>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace SharedData::Sync
{
    /**
     * @brief Directory walker that produces a sorted @ref ScanNode tree directly.
     *
     * Mirrors the scanner contract of @ref Utility::DeepDirectoryWalker (the caller supplies a scanner that returns
     * a batch of @ref DirectoryEntry for one directory, given relative to the root), but stitches the results into a
     * nested ScanNode tree with:
     *
     *  - sibling sort by name applied per directory as entries arrive, and
     *  - @ref ScanNode::subtreeFileCount / @ref ScanNode::subtreeByteTotal accumulated
     *    when the subtree completes.
     *
     * No second pass is needed. Each directory's children are assigned once, sorted, before any of
     * them is queued, so the queued pointers stay valid.
     */
    template <typename WalkErrorType, typename ScannerT>
    requires std::is_invocable_r_v<
        std::expected<std::vector<SharedData::DirectoryEntry>, WalkErrorType>,
        ScannerT,
        Paths::RelativePath const&>
    class TreeDirectoryWalker : public Utility::BaseDirectoryWalker
    {
      public:
        /**
         * @param scanner Lists one directory, given relative to the root.
         * @param recursive When false only the root is listed. Its subdirectories stay in the tree with
         *        @ref ScanNode::childrenKnown set to false so the diff never deletes what nobody saw.
         * @param isUnreadable Classifies a scanner error of a directory below the root. A directory it
         *        accepts stays in the tree as @ref Availability::Unreadable and the walk goes on, every
         *        other error ends the walk.
         * @param requireLocalNames Names must be creatable on the local filesystem, set for remote trees whose
         *        entries may be downloaded. Others are kept as @ref Availability::InvalidName.
         * @param excludedSuffixes Names ending in one of these, the temp files of transfers, are kept as
         *        @ref Availability::Excluded so a sync neither copies nor deletes them.
         */
        template <typename ForwardingScannerT = ScannerT>
        requires std::is_same_v<std::decay_t<ForwardingScannerT>, ScannerT>
        explicit TreeDirectoryWalker(
            ForwardingScannerT&& scanner,
            bool recursive = true,
            std::function<bool(WalkErrorType const&)> isUnreadable = {},
            bool requireLocalNames = false,
            std::vector<std::string> excludedSuffixes = {}
        )
            : scanner_{std::forward<ForwardingScannerT>(scanner)}
            , recursive_{recursive}
            , requireLocalNames_{requireLocalNames}
            , excludedSuffixes_{std::move(excludedSuffixes)}
            , isUnreadable_{std::move(isUnreadable)}
        {
            root_.type = SharedData::FileType::Directory;
            root_.childrenKnown = true;
            queue_.push_back(QueuedDir{.node = &root_, .relativePath = {}, .depth = 0});
            ++totalEntries_;
        }

        /**
         * @brief Moves the built tree out of the walker. Must only be called after
         *        @ref completed() returns true.
         */
        ScanNode ejectTree() &&
        {
            finalizeCounts(root_);
            return std::move(root_);
        }

        std::size_t totalEntries() const override
        {
            return totalEntries_;
        }

        bool completed() const override
        {
            return queue_.empty();
        }

        void reset()
        {
            root_ = ScanNode{};
            root_.type = SharedData::FileType::Directory;
            root_.childrenKnown = true;
            queue_.clear();
            queue_.push_back(QueuedDir{.node = &root_, .relativePath = {}, .depth = 0});
            currentIndex_ = 0;
            totalBytes_ = 0;
            totalEntries_ = 1;
        }

        /**
         * @brief Scan one directory from the BFS queue. @return true when the walker is done.
         */
        std::expected<bool, WalkErrorType> walk()
        {
            if (queue_.empty())
                return true;

            const auto pending = queue_.front();
            queue_.pop_front();

            auto result = scanner_(pending.relativePath);
            if (!result)
            {
                const bool belowRoot = pending.depth > 0;
                if (!belowRoot || !isUnreadable_ || !isUnreadable_(result.error()))
                    return std::unexpected(std::move(result).error());
                // Unknown content must never look like empty content, the diff would delete the other side.
                pending.node->availability = Availability::Unreadable;
                pending.node->childrenKnown = false;
                ++currentIndex_;
                return queue_.empty();
            }

            auto rawChildren = std::move(result).value();

            // Every "." and "..", a server may send them more than once.
            std::erase_if(rawChildren, [](SharedData::DirectoryEntry const& entry) {
                return entry.name == "." || entry.name == "..";
            });

            std::vector<ScanNode> children;
            children.reserve(rawChildren.size());
            for (auto& raw : rawChildren)
            {
                if (raw.type == SharedData::FileType::Regular)
                    totalBytes_ += raw.size;

                // The listed name as it is, "x/.." or a name that was not UTF-8 stays an invalid name.
                const auto availability = nameAvailability(raw);
                std::string nameUtf8 = std::move(raw.name);
                children.push_back(
                    ScanNode{
                        .name = std::move(nameUtf8),
                        .type = raw.type,
                        .size = raw.size,
                        .mtime = raw.mtime,
                        .mtimeNsec = raw.mtimeNsec,
                        .mtimePrecision = raw.mtimePrecision,
                        .permissions = raw.permissions,
                        .linkTarget = std::move(raw.linkTarget),
                        .uid = raw.uid,
                        .gid = raw.gid,
                        .children = {},
                        .subtreeFileCount = 0,
                        .subtreeByteTotal = 0,
                        .childrenKnown = recursive_ || raw.type != SharedData::FileType::Directory,
                        .availability = availability,
                    }
                );
                ++totalEntries_;
            }
            std::sort(
                children.begin(),
                children.end(),
                [](ScanNode const& lhs, ScanNode const& rhs)
                {
                    return lhs.name < rhs.name;
                }
            );

            // The children vector is final from here on, so pointers into it stay valid while queued.
            pending.node->children = std::move(children);
            if (recursive_)
            {
                for (auto& child : pending.node->children)
                {
                    if (child.type != SharedData::FileType::Directory || child.availability != Availability::Listed)
                        continue;
                    queue_.push_back(
                        QueuedDir{
                            .node = &child,
                            // Listed names are valid segments, see nameAvailability.
                            .relativePath = pending.relativePath / *Paths::PathSegment::make(child.name),
                            .depth = pending.depth + 1,
                        }
                    );
                }
            }

            ++currentIndex_;
            return queue_.empty();
        }

        std::expected<void, WalkErrorType> walkAll()
        {
            decltype(walk()) res;
            do
            {
                res = walk();
                if (!res)
                    return std::unexpected(std::move(res).error());
            } while (!res.value());
            return {};
        }

      private:
        /**
         * @brief Post-order subtree-metric fill. Runs once, on eject.
         */
        static void finalizeCounts(ScanNode& node)
        {
            node.subtreeFileCount = 0;
            node.subtreeByteTotal = 0;
            for (auto& child : node.children)
            {
                if (child.availability != Availability::Listed)
                    continue;
                if (child.type == SharedData::FileType::Directory)
                {
                    finalizeCounts(child);
                    node.subtreeFileCount += child.subtreeFileCount;
                    node.subtreeByteTotal += child.subtreeByteTotal;
                }
                else
                {
                    node.subtreeFileCount += 1;
                    node.subtreeByteTotal += child.size;
                }
            }
        }

        static bool isTransferable(SharedData::FileType type)
        {
            return type == SharedData::FileType::Regular || type == SharedData::FileType::Directory ||
                type == SharedData::FileType::Symlink;
        }

        Availability nameAvailability(SharedData::DirectoryEntry const& entry) const
        {
            auto const& name = entry.name;
            const auto type = entry.type;
            const auto segment = entry.nameSegment();
            if (!segment)
                return Availability::InvalidName;
            if (requireLocalNames_ && !Paths::LocalPathSegment::make(*segment).has_value())
                return Availability::InvalidName;
            const bool isTemporary = !excludedSuffixes_.empty() &&
                (name.contains(temporaryCopyMark) ||
                    std::ranges::any_of(
                        excludedSuffixes_,
                        [&name](std::string const& suffix)
                        {
                            return !suffix.empty() && name.size() > suffix.size() && name.ends_with(suffix);
                        }
                    ));
            return isTransferable(type) && !isTemporary ? Availability::Listed : Availability::Excluded;
        }

        struct QueuedDir
        {
            ScanNode* node;
            Paths::RelativePath relativePath;
            std::size_t depth;
        };

        ScannerT scanner_;
        bool recursive_{true};
        bool requireLocalNames_{false};
        std::vector<std::string> excludedSuffixes_{};
        std::function<bool(WalkErrorType const&)> isUnreadable_{};
        ScanNode root_{};
        std::deque<QueuedDir> queue_{};
        std::size_t totalEntries_{0};
    };
}
