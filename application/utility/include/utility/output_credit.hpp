#pragma once

#include <atomic>
#include <cstddef>

namespace Utility
{
    /**
     * @brief The producer side of terminal output flow control: how much output may still be passed on while the
     *        page has not acknowledged what it wrote into its terminal.
     *
     * The producer spends what it passes on and stops once nothing is available, the page acknowledges what its
     * terminal processed. Spending and acknowledging may happen on different threads.
     */
    class OutputCredit
    {
      public:
        /**
         * @brief Output that may wait unacknowledged by default. A few frames of work for the terminal, so the page
         *        stays responsive, and enough to keep it busy during the round trip of an acknowledgement.
         */
        static constexpr std::size_t defaultLimit = 1024u * 1024u;

        /**
         * @param limit How many bytes may wait unacknowledged.
         */
        explicit OutputCredit(std::size_t limit = defaultLimit) noexcept;

        /**
         * @brief How many bytes may be passed on now, 0 while the producer must wait for an acknowledgement.
         */
        std::size_t available() const noexcept;

        /**
         * @brief Bytes passed on and not acknowledged yet.
         */
        std::size_t outstanding() const noexcept;

        /**
         * @brief Records @p bytes passed on. Passing on more than is available is allowed, the excess waits for
         *        acknowledgements like the rest.
         */
        void spend(std::size_t bytes) noexcept;

        /**
         * @brief Records @p bytes the page is done with. More than is outstanding acknowledges everything.
         */
        void acknowledge(std::size_t bytes) noexcept;

      private:
        std::size_t limit_;
        std::atomic<std::size_t> outstanding_;
    };
}
