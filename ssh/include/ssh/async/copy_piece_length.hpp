#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace SecureShell
{
    /**
     * @brief How much of a file one request to copy on the server covers. Follows how fast the server copies, so that
     *        progress, pause and cancel take effect within a moment on slow and fast disks.
     */
    class CopyPieceLength
    {
      public:
        static constexpr std::uint64_t mebibyte = 1024u * 1024u;
        static constexpr std::uint64_t smallest = mebibyte;
        static constexpr std::uint64_t largest = 64u * mebibyte;
        static constexpr std::uint64_t initial = 4u * mebibyte;
        /** @brief How long a piece should take the server. */
        static constexpr std::chrono::milliseconds target{250};

        std::uint64_t bytes() const noexcept
        {
            return bytes_;
        }

        /**
         * @brief Takes in how long the server took for a piece. One shorter than @ref smallest tells too little.
         */
        void record(std::uint64_t copied, std::chrono::steady_clock::duration took) noexcept
        {
            if (copied < smallest)
                return;
            // One measurement moves it by a factor of 4 at most, a single hiccup says little.
            const auto lower = std::max(smallest, bytes_ / 4u);
            const auto upper = std::min(largest, bytes_ * 4u);
            const auto seconds = std::max(std::chrono::duration<double>(took).count(), 1e-6);
            const auto fitting = static_cast<double>(copied) * std::chrono::duration<double>(target).count() / seconds;
            bytes_ = static_cast<std::uint64_t>(
                std::clamp(fitting, static_cast<double>(lower), static_cast<double>(upper))
            );
        }

      private:
        std::uint64_t bytes_{initial};
    };
}
