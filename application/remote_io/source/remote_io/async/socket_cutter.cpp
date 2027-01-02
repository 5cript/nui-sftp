#include <remote_io/async/socket_cutter.hpp>

#include <fmt/format.h>

#ifdef _WIN32
#    include <winsock2.h>
#    include <windows.h>
#else
#    include <fcntl.h>
#    include <sys/socket.h>
#    include <unistd.h>
#endif

#include <cerrno>
#include <cstring>
#include <utility>

namespace RemoteIo
{
#ifdef _WIN32
    std::expected<SocketCutter, std::string> SocketCutter::duplicate(NativeSocket socket)
    {
        WSAPROTOCOL_INFOW information{};
        if (WSADuplicateSocketW(socket, GetCurrentProcessId(), &information) != 0)
            return std::unexpected(fmt::format("Duplicating the socket failed: {}", WSAGetLastError()));
        const auto duplicate = WSASocketW(
            FROM_PROTOCOL_INFO,
            FROM_PROTOCOL_INFO,
            FROM_PROTOCOL_INFO,
            &information,
            0,
            WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT
        );
        if (duplicate == INVALID_SOCKET)
            return std::unexpected(fmt::format("Opening the duplicate of the socket failed: {}", WSAGetLastError()));
        return SocketCutter{duplicate};
    }

    void SocketCutter::cut() const noexcept
    {
        if (duplicate_ != invalidNativeSocket)
            shutdown(duplicate_, SD_BOTH);
    }

    void SocketCutter::close() noexcept
    {
        if (duplicate_ != invalidNativeSocket)
            closesocket(std::exchange(duplicate_, invalidNativeSocket));
    }
#else
    std::expected<SocketCutter, std::string> SocketCutter::duplicate(NativeSocket socket)
    {
        // Atomically close-on-exec, a process spawned by another thread meanwhile would inherit it.
        const auto duplicate = fcntl(socket, F_DUPFD_CLOEXEC, 0);
        if (duplicate < 0)
            return std::unexpected(fmt::format("Duplicating the socket failed: {}", std::strerror(errno)));
        return SocketCutter{duplicate};
    }

    void SocketCutter::cut() const noexcept
    {
        if (duplicate_ != invalidNativeSocket)
            ::shutdown(duplicate_, SHUT_RDWR);
    }

    void SocketCutter::close() noexcept
    {
        if (duplicate_ != invalidNativeSocket)
            ::close(std::exchange(duplicate_, invalidNativeSocket));
    }
#endif

    SocketCutter::SocketCutter(NativeSocket duplicate)
        : duplicate_{duplicate}
    {}

    SocketCutter::~SocketCutter()
    {
        close();
    }

    SocketCutter::SocketCutter(SocketCutter&& other) noexcept
        : duplicate_{std::exchange(other.duplicate_, invalidNativeSocket)}
    {}

    SocketCutter& SocketCutter::operator=(SocketCutter&& other) noexcept
    {
        if (this != &other)
        {
            close();
            duplicate_ = std::exchange(other.duplicate_, invalidNativeSocket);
        }
        return *this;
    }
}
