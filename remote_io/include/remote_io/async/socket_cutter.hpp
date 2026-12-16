#pragma once

#include <remote_io/async/native_socket.hpp>

#include <expected>
#include <string>

namespace RemoteIo
{
    /**
     * @brief Shuts a socket down from any thread, while another thread may be blocked on it.
     *
     * It holds a duplicate of the handle, so the socket stays the same one when its owner closes its handle meanwhile
     * and a new socket gets that handle's number.
     */
    class SocketCutter
    {
      public:
        /**
         * @brief Duplicates @p socket, which stays open and with its owner.
         */
        static std::expected<SocketCutter, std::string> duplicate(NativeSocket socket);

        /**
         * @brief A cutter of no socket, its cut does nothing.
         */
        SocketCutter() = default;
        ~SocketCutter();
        SocketCutter(SocketCutter const&) = delete;
        SocketCutter& operator=(SocketCutter const&) = delete;
        SocketCutter(SocketCutter&& other) noexcept;
        SocketCutter& operator=(SocketCutter&& other) noexcept;

        /**
         * @brief Shuts both directions of the socket down: a read or write blocked on it returns at once, every later
         *        one fails. Callable from any thread and more than once, not during a move or the destruction.
         */
        void cut() const noexcept;

      private:
        explicit SocketCutter(NativeSocket duplicate);
        void close() noexcept;

      private:
        NativeSocket duplicate_{invalidNativeSocket};
    };
}
