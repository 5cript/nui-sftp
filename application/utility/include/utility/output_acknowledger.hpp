#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace Utility
{
    class OutputAcknowledger;

    /**
     * @brief Stands for one piece of received output until the terminal processed it. Completing it, or destroying it
     *        uncompleted, tells the acknowledger, so output that never reaches a terminal is acknowledged as well.
     */
    class OutputReceipt
    {
      public:
        /**
         * @brief A receipt for nothing, completing it does nothing.
         */
        OutputReceipt() = default;
        ~OutputReceipt();
        OutputReceipt(OutputReceipt const&) = delete;
        OutputReceipt& operator=(OutputReceipt const&) = delete;
        OutputReceipt(OutputReceipt&& other) noexcept;
        OutputReceipt& operator=(OutputReceipt&& other) noexcept;

        /**
         * @brief The output is processed. Only the first call counts.
         */
        void complete();

        /**
         * @brief Bytes not completed yet.
         */
        std::size_t bytes() const noexcept;

      private:
        friend class OutputAcknowledger;
        OutputReceipt(std::weak_ptr<OutputAcknowledger> owner, std::size_t bytes);

        std::weak_ptr<OutputAcknowledger> owner_{};
        std::size_t bytes_{0u};
    };

    /**
     * @brief The page side of terminal output flow control: tells the producer which received output the terminal
     *        processed, in batches.
     *
     * A batch is sent once enough output is processed, and whenever nothing received is left unprocessed, so a quiet
     * producer is never left waiting for a batch to fill up.
     */
    class OutputAcknowledger : public std::enable_shared_from_this<OutputAcknowledger>
    {
      public:
        /**
         * @brief Processed bytes collected before an acknowledgement is sent by default, a small part of
         *        OutputCredit::defaultLimit.
         */
        static constexpr std::size_t defaultBatch = 64u * 1024u;

        /**
         * @param acknowledge Sends an acknowledgement of that many bytes to the producer.
         * @param batch Processed bytes collected before an acknowledgement is sent.
         */
        static std::shared_ptr<OutputAcknowledger>
        create(std::function<void(std::size_t)> acknowledge, std::size_t batch = defaultBatch);

        ~OutputAcknowledger() = default;
        OutputAcknowledger(OutputAcknowledger const&) = delete;
        OutputAcknowledger& operator=(OutputAcknowledger const&) = delete;
        OutputAcknowledger(OutputAcknowledger&&) = delete;
        OutputAcknowledger& operator=(OutputAcknowledger&&) = delete;

        /**
         * @brief Records @p bytes received from the producer.
         * @return The receipt to complete once the terminal processed them.
         */
        OutputReceipt receive(std::size_t bytes);

        /**
         * @brief Received bytes whose receipt is not completed yet.
         */
        std::size_t unprocessed() const noexcept;

      private:
        friend class OutputReceipt;
        OutputAcknowledger(std::function<void(std::size_t)> acknowledge, std::size_t batch);

        void processed(std::size_t bytes);

        std::function<void(std::size_t)> acknowledge_;
        std::size_t batch_;
        std::size_t unprocessed_{0u};
        std::size_t collected_{0u};
    };
}
