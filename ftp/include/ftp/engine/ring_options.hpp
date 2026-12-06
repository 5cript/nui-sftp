#pragma once

#include <remote_io/transfer_rate_limiter.hpp>

#include <cstddef>
#include <memory>

namespace FileTransferProtocol
{
    /**
     * @brief The slots of the ring of one asynchronous transfer.
     */
    struct RingOptions
    {
        /** @brief How many chunks one side runs ahead of the other at most. */
        std::size_t slots{4u};
        /** @brief The bytes of one slot, every chunk but the last fills one. */
        std::size_t chunkSize{256u * 1024u};
        /** @brief Shared by the transfers of the connection. One of its own without a connection, nothing limits it. */
        std::shared_ptr<RemoteIo::TransferRateLimiter> rateLimiter = RemoteIo::TransferRateLimiter::create();
    };
}
