#pragma once

#include <shared_data/file_operations/operation_added.hpp>
#include <shared_data/file_operations/operation_completed.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief The operation queue of a simulated session: takes the time of a real transfer and reports like the
     *        backend of the app. The work on the files itself is handed in with the operations.
     */
    class TransferQueue
    {
      public:
        /** @brief Sends an event of the queue, named without its session. */
        using Emit = std::function<void(std::string const& event, nlohmann::json const& payload)>;

        enum class ProgressKind
        {
            /** @brief Bytes of one file. */
            Single,
            /** @brief Bytes of many files, with those in flight. */
            Bulk,
            /** @brief A number of items without bytes. */
            Items,
            None,
        };

        struct Entry
        {
            std::string shownPath{};
            std::uint64_t size{0};
            /** @brief Called once the entry arrived. */
            std::function<void()> apply{};
        };

        /** @brief What a scan found. */
        struct Scanned
        {
            std::size_t entries{0u};
            std::uint64_t bytes{0u};
        };

        struct Operation
        {
            SharedData::OperationAdded added{};
            std::vector<Entry> entries{};
            ProgressKind progressKind{ProgressKind::Single};
            /** @brief The event for the progress of the transfer. */
            std::string progressEvent{};
            /** @brief The event for the scan before it, empty without one. */
            std::string scanEvent{};
            /** @brief The result of an operation that only scans, otherwise it follows from the entries. */
            std::optional<Scanned> scanned{};
            double bytesPerSecond{0.0};
            /** @brief Called after the end was reported, with false when it was canceled. */
            std::function<void(bool)> onEnd{};
            /** @brief Called with every step of the progress, done and total bytes. */
            std::function<void(std::uint64_t, std::uint64_t)> onProgress{};
        };

        /**
         * @param clock Gives the Unix time in seconds.
         */
        TransferQueue(Emit emit, std::function<std::int64_t()> clock);

        void add(Operation operation);
        void advance(std::chrono::milliseconds passed);

        void pause(bool isPaused);
        bool isPaused() const;
        /**
         * @param keepPartialFiles What has arrived stays and can go on later, for transfers that offer it.
         */
        void cancel(std::string const& operationId, bool keepPartialFiles = false);
        void cancelAll(bool keepPartialFiles = false);

        /**
         * @brief Queues a canceled transfer again that kept its partial files.
         *
         * @return False when nothing was kept of it.
         */
        bool continueKept(std::string const& operationId);
        /** @brief Deletes what was kept of a canceled transfer and takes it out of the list. */
        void discardKept(std::string const& operationId);
        /** @brief Leaves what was kept where it is, the transfer does not go on. */
        void forgetKept(std::string const& operationId);
        void move(std::string const& operationId, std::size_t newIndex);

        /**
         * @brief Limits in KiB/s, 0 for none.
         */
        void limitRates(bool isEnabled, int download, int upload);

      private:
        struct Running
        {
            std::size_t index{0u};
            double done{0.0};
        };

        struct Queued
        {
            Operation operation{};
            std::uint64_t totalBytes{0u};
            bool hasStarted{false};
            std::chrono::milliseconds scanLeft{0};
            std::chrono::milliseconds sinceProgress{0};
            std::chrono::milliseconds elapsed{0};
            std::size_t nextEntry{0u};
            std::size_t finishedEntries{0u};
            std::uint64_t finishedBytes{0u};
            std::vector<Running> running{};
        };

        /** @return True once the operation is through. */
        bool advance(Queued& queued, std::chrono::milliseconds passed);
        void start(Queued& queued);
        void reportScan(Queued const& queued, bool isDone);
        void reportProgress(Queued const& queued);
        void finish(Queued queued, SharedData::OperationCompletionReason reason);
        void endCanceled(Queued queued, bool keepPartialFiles);
        double rateOf(Queued const& queued) const;
        double costOf(Queued const& queued, std::size_t index) const;
        static std::uint64_t shownBytes(Queued const& queued, Running const& running, double cost);

        Emit emit_;
        std::function<std::int64_t()> clock_;
        std::deque<Queued> queue_{};
        /** @brief Canceled transfers with their partial files, by operation. */
        std::map<std::string, Queued> kept_{};
        bool isPaused_{false};
        bool isLimited_{false};
        int downloadLimit_{0};
        int uploadLimit_{0};
    };
}
