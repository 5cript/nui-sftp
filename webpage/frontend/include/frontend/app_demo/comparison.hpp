#pragma once

#include <frontend/app_demo/file_tree.hpp>

#include <shared_data/sync/diff_snapshot.hpp>
#include <shared_data/sync/diff_tree_store.hpp>
#include <shared_data/sync/enqueue_plan_entry.hpp>
#include <shared_data/sync/scan_node.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief Compares a local with a remote folder with the code of the app.
     */
    class Comparison
    {
      public:
        struct Folder
        {
            std::string path{};
            FileNode const* node{nullptr};
        };

        /**
         * @param sessionId The id the app gave the comparison.
         */
        Comparison(std::string sessionId, Folder const& local, Folder const& remote);

        SharedData::Sync::DiffSnapshot
        recompute(SharedData::Sync::DiffOptions const& options, SharedData::Sync::LoadedParents const& loadedParents);
        std::vector<SharedData::Sync::DiffTreeNode>
        children(SharedData::Sync::DiffSection section, std::string const& parent);
        std::vector<SharedData::Sync::EnqueuePlanEntry>
        plan(SharedData::Sync::DiffSection section, std::vector<std::string> const& selected);

        std::string const& localPath() const;
        std::string const& remotePath() const;

      private:
        SharedData::Sync::DiffTreeStore& storeOf(SharedData::Sync::DiffSection section);
        SharedData::Sync::ScanTrees trees() const;

        std::string sessionId_;
        std::string localPath_;
        std::string remotePath_;
        SharedData::Sync::ScanNode local_;
        SharedData::Sync::ScanNode remote_;
        SharedData::Sync::DiffTreeStore uploads_{};
        SharedData::Sync::DiffTreeStore downloads_{};
        SharedData::Sync::DiffTreeStore deletes_{};
        std::uint64_t generation_{0u};
    };
}
