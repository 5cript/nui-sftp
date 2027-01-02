#include <frontend/app_demo/comparison.hpp>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace Sync = SharedData::Sync;

    namespace
    {
        Sync::ScanNode scanned(FileNode const& node)
        {
            Sync::ScanNode result{
                .name = node.name,
                .type = node.isDirectory ? SharedData::FileType::Directory : SharedData::FileType::Regular,
                .size = node.size,
                .mtime = static_cast<std::uint64_t>(node.modified),
                .permissions = static_cast<std::filesystem::perms>(node.permissions),
            };
            for (auto const& child : node.children)
            {
                auto& added = result.children.emplace_back(scanned(child));
                result.subtreeFileCount += child.isDirectory ? added.subtreeFileCount : 1u;
                result.subtreeByteTotal += child.isDirectory ? added.subtreeByteTotal : child.size;
            }
            return result;
        }

        std::vector<Sync::SectionChildren>
        loaded(Sync::DiffTreeStore& store, std::vector<std::string> parents, Sync::ScanTrees const& trees)
        {
            // Directories above others come first, their children have to exist before they are asked for.
            std::ranges::sort(
                parents,
                {},
                [](std::string const& parent)
                {
                    return std::pair{parent.size(), parent};
                }
            );
            std::vector<Sync::SectionChildren> result{{.children = store.loadChildren({}, trees)}};
            for (auto& parent : parents)
            {
                if (parent.empty() || store.find(parent) == nullptr)
                    continue;
                auto children = store.loadChildren(parent, trees);
                result.push_back({.parentRelKey = std::move(parent), .children = std::move(children)});
            }
            return result;
        }
    }

    Comparison::Comparison(std::string sessionId, Folder const& local, Folder const& remote)
        : sessionId_{std::move(sessionId)}
        , localPath_{local.path}
        , remotePath_{remote.path}
        , local_{scanned(*local.node)}
        , remote_{scanned(*remote.node)}
    {}

    Sync::DiffSnapshot Comparison::recompute(Sync::DiffOptions const& options, Sync::LoadedParents const& loadedParents)
    {
        for (auto* const store : {&uploads_, &downloads_, &deletes_})
            store->clear(options);
        ++generation_;
        Sync::StoreDiffSink sink{uploads_, downloads_, deletes_};
        Sync::diffScanTrees(local_, remote_, options, sink);
        for (auto* const store : {&uploads_, &downloads_, &deletes_})
            store->finalize();
        return {
            .summary =
                {
                    .sessionId = Ids::makeSyncSessionId(sessionId_),
                    .uploads = uploads_.summary(),
                    .downloads = downloads_.summary(),
                    .deletes = deletes_.summary(),
                    .entriesCompared = sink.lastCompared(),
                    .generation = generation_,
                    .blockedCount = sink.blockedCount(),
                    .blockedSamples = sink.blockedSamples(),
                },
            .uploads = loaded(uploads_, loadedParents.uploads, trees()),
            .downloads = loaded(downloads_, loadedParents.downloads, trees()),
            .deletes = loaded(deletes_, loadedParents.deletes, trees()),
        };
    }

    std::vector<Sync::DiffTreeNode> Comparison::children(Sync::DiffSection section, std::string const& parent)
    {
        return storeOf(section).loadChildren(parent, trees());
    }

    std::vector<Sync::EnqueuePlanEntry>
    Comparison::plan(Sync::DiffSection section, std::vector<std::string> const& selected)
    {
        return storeOf(section).buildPlan(std::unordered_set<std::string>{selected.begin(), selected.end()}, trees());
    }

    std::string const& Comparison::localPath() const
    {
        return localPath_;
    }

    std::string const& Comparison::remotePath() const
    {
        return remotePath_;
    }

    Sync::DiffTreeStore& Comparison::storeOf(Sync::DiffSection section)
    {
        if (section == Sync::DiffSection::Upload)
            return uploads_;
        return section == Sync::DiffSection::Download ? downloads_ : deletes_;
    }

    Sync::ScanTrees Comparison::trees() const
    {
        return {.local = &local_, .remote = &remote_};
    }
}
