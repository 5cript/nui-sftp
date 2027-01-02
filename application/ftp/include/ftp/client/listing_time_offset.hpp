#pragma once

#include <chrono>
#include <cstddef>
#include <mutex>
#include <optional>

namespace FileTransferProtocol
{
    /**
     * @brief How far the times a server lists are ahead of UTC, shared by the control connections of a session on any
     *        strand. LIST names no time zone: vsftpd and proftpd print UTC, IIS and pure-ftpd their local time, with
     *        the offset of today for every file. A proftpd set to local time uses the offset of each file's date, then
     *        this is that of recent files. Measured once and kept until a connection is lost: the server behind the
     *        next one may have been set up anew.
     */
    class ListingTimeOffset
    {
      public:
        /** @brief Nothing until it was measured. */
        std::optional<std::chrono::minutes> known() const;
        void remember(std::chrono::minutes offset);
        /**
         * @brief No file of a listing told the offset. Once @p failuresUntilUtc listings failed it is taken for zero,
         *        a server that refuses every MDTM is not asked in all of them.
         */
        void countFailure();
        void forget();

        static constexpr std::size_t failuresUntilUtc{10u};

      private:
        mutable std::mutex mutex_{};
        std::optional<std::chrono::minutes> offset_{};
        std::size_t failures_{0u};
    };

    /**
     * @brief The offset of a server that lists a file as modified at @p listed, with minutes, and that tells @p
     * modified for it in UTC.
     *
     * @return Nothing when no time zone is that far from UTC, the file changed in between.
     */
    std::optional<std::chrono::minutes>
    listingTimeOffsetBetween(std::chrono::local_seconds listed, std::chrono::sys_seconds modified);
}
