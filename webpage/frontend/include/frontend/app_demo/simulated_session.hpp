#pragma once

#include <frontend/app_demo/comparison.hpp>
#include <frontend/app_demo/shell.hpp>
#include <frontend/app_demo/transfer_queue.hpp>
#include <frontend/app_demo/world.hpp>

#include <shared_data/file_tracking/tracked_entry.hpp>
#include <shared_data/file_tracking/watch_progress.hpp>

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief A connection of the app to the simulated server: its terminals, its operation queue, the comparisons and
     *        the tracked files.
     */
    class SimulatedSession
    {
      public:
        /**
         * @param world Outlives the session.
         */
        SimulatedSession(World& world, std::string id);
        SimulatedSession(SimulatedSession const&) = delete;
        SimulatedSession(SimulatedSession&&) = delete;
        SimulatedSession& operator=(SimulatedSession const&) = delete;
        SimulatedSession& operator=(SimulatedSession&&) = delete;
        ~SimulatedSession() = default;

        /**
         * @brief Answers a call of the app.
         *
         * @param scope What the call is for: "Session", "OperationQueue" or "FileTracker".
         * @param name The call without its scope and the id of the session.
         * @return False for a call it does not know.
         */
        bool call(std::string_view scope, std::string_view name, nlohmann::json const& arguments, Reply const& reply);

        void advance(std::chrono::milliseconds passed);

        /** @brief A terminal does not wait for a new command. */
        bool isTerminalBusy() const;

        /**
         * @brief Lists an open document under the tracked files.
         */
        void trackDocument(std::string const& documentId, std::string const& path);
        void endDocument(std::string const& documentId);

        /**
         * @brief Saves an open document on the server, shown in the queue like any upload.
         */
        void saveDocument(
            std::string const& documentId,
            std::string const& path,
            std::string content,
            std::function<void()> onSaved
        );

        /**
         * @brief Uploads a tracked local file again.
         */
        void localFileChanged(std::string const& path);

      private:
        struct Watch
        {
            SharedData::TrackedEntry entry{};
            std::optional<SharedData::WatchSync> lastSync{};
        };

        bool callChannel(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callFiles(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callTransfers(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callComparison(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callQueue(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callTracker(std::string_view name, nlohmann::json const& arguments, Reply const& reply);

        nlohmann::json listing(std::string const& path) const;
        void addSingle(bool isUpload, nlohmann::json const& arguments);
        std::size_t addBulk(bool isUpload, nlohmann::json const& arguments);
        void addDelete(nlohmann::json const& arguments);
        void addCopy(nlohmann::json const& arguments);
        void addArchive(bool isUpload, nlohmann::json const& arguments);
        void addRename(nlohmann::json const& arguments);
        void openComparison(nlohmann::json const& arguments);
        nlohmann::json executeComparison(nlohmann::json const& request);

        void sendOutput(std::string const& channelId, std::string const& output);
        void sendEntry(Watch const& watch);
        void sendProgress(Watch const& watch);
        void synchronizeWatch(std::string const& watchId);

        World* world_;
        std::string id_;
        TransferQueue queue_;
        std::map<std::string, std::unique_ptr<Shell>, std::less<>> terminals_{};
        std::map<std::string, std::unique_ptr<Comparison>, std::less<>> comparisons_{};
        std::map<std::string, Watch, std::less<>> watches_{};
    };
}
