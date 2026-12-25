#include <proxy/targets.hpp>

#include <boost/asio/ip/address.hpp>

#include <algorithm>
#include <tuple>

namespace Proxy
{
    namespace
    {
        bool isAddress(std::string const& host)
        {
            boost::system::error_code error{};
            std::ignore = boost::asio::ip::make_address(host, error);
            return !error;
        }
    }

    bool looksUpLocally(ProxyRoute const& route, std::string const& host)
    {
        return route.kind == ProxyKind::Socks5 && !route.remoteNameResolution && !isAddress(host);
    }

    Clock::time_point handshakeEnd(Clock::time_point deadline, std::size_t targetsLeft)
    {
        const auto now = Clock::now();
        const auto timeLeft = std::max(deadline - now, Clock::duration::zero());
        return now + timeLeft / static_cast<Clock::rep>(std::max<std::size_t>(targetsLeft, 1u));
    }

    bool triesNextTarget(ProxyError const& error, Clock::time_point deadline)
    {
        if (Clock::now() >= deadline)
            return false;
        return error.kind == ProxyErrorKind::TargetUnreachable || error.kind == ProxyErrorKind::TimedOut;
    }
}
