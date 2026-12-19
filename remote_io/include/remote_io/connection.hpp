#pragma once

#include <remote_io/remote_error.hpp>
#include <remote_io/remote_file_system.hpp>
#include <remote_io/transfer_rate_limiter.hpp>

#include <expected>
#include <future>
#include <memory>

namespace RemoteIo
{
    /**
     * @brief A logged in connection to a server, whatever protocol it speaks. Its protocol takes a callback for its
     *        loss when it is made.
     */
    class IConnection
    {
      public:
        IConnection() = default;
        virtual ~IConnection() = default;
        IConnection(IConnection const&) = delete;
        IConnection& operator=(IConnection const&) = delete;
        IConnection(IConnection&&) = delete;
        IConnection& operator=(IConnection&&) = delete;

        /**
         * @brief Starts processing the connection.
         */
        virtual void start() = 0;

        /**
         * @brief Cuts the connection off before its destruction: whatever waits for the server ends with an error at
         *        once and later calls fail, so closing the files and channels that follow waits for nothing. No loss is
         *        reported from then on. Callable from any thread and more than once.
         */
        virtual void cutOff() noexcept = 0;

        /**
         * @brief Opens a file system on the connection, which owns it. Callable from any thread.
         */
        virtual std::future<std::expected<std::weak_ptr<IRemoteFileSystem>, RemoteError>> createFileSystem() = 0;

        /**
         * @brief The transfer rate limiter all transfers of the connection share. Callable from any thread.
         */
        virtual std::shared_ptr<TransferRateLimiter> rateLimiter() const = 0;
    };
}
