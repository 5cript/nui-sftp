#include <proxy/bypass.hpp>

#include <boost/asio/ip/address.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>

namespace Proxy
{
    namespace
    {
        namespace ip = boost::asio::ip;

        std::string_view trimmed(std::string_view text)
        {
            const auto first = text.find_first_not_of(" \t");
            if (first == std::string_view::npos)
                return {};
            const auto last = text.find_last_not_of(" \t");
            return text.substr(first, last - first + 1);
        }

        /** @brief Lower case, brackets of an IPv6 literal and a trailing dot removed. */
        std::string normalized(std::string_view name)
        {
            if (name.size() >= 2 && name.front() == '[' && name.back() == ']')
                name = name.substr(1, name.size() - 2);
            if (name.ends_with('.'))
                name.remove_suffix(1);
            std::string lower{name};
            std::ranges::transform(
                lower,
                lower.begin(),
                [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                }
            );
            return lower;
        }

        std::optional<ip::address> addressOf(std::string const& text)
        {
            boost::system::error_code error{};
            const auto address = ip::make_address(text, error);
            if (error)
                return std::nullopt;
            return address;
        }

        /** @brief Whether the first @p bits bits of both byte arrays are equal. */
        template <typename Bytes>
        bool samePrefix(Bytes const& left, Bytes const& right, unsigned bits)
        {
            const auto wholeBytes = bits / 8u;
            if (!std::equal(left.begin(), left.begin() + wholeBytes, right.begin()))
                return false;
            const auto restBits = bits % 8u;
            if (restBits == 0u)
                return true;
            const auto mask = static_cast<unsigned char>(0xffu << (8u - restBits));
            return (left[wholeBytes] & mask) == (right[wholeBytes] & mask);
        }

        bool inRange(ip::address const& host, std::string_view range)
        {
            const auto slash = range.find('/');
            const auto network = addressOf(std::string{range.substr(0, slash)});
            const auto bitsText = range.substr(slash + 1);
            unsigned bits = 0u;
            const auto [end, error] = std::from_chars(bitsText.data(), bitsText.data() + bitsText.size(), bits);
            if (!network || error != std::errc{} || end != bitsText.data() + bitsText.size())
                return false;
            if (host.is_v4() && network->is_v4() && bits <= 32u)
                return samePrefix(host.to_v4().to_bytes(), network->to_v4().to_bytes(), bits);
            if (host.is_v6() && network->is_v6() && bits <= 128u)
                return samePrefix(host.to_v6().to_bytes(), network->to_v6().to_bytes(), bits);
            return false;
        }

        bool matches(std::string const& entry, std::string const& host, std::optional<ip::address> const& hostAddress)
        {
            if (entry.contains('/'))
                return hostAddress && inRange(*hostAddress, entry);
            if (const auto entryAddress = addressOf(entry))
                return hostAddress && *hostAddress == *entryAddress;
            const auto name = entry.starts_with('.') ? entry.substr(1) : entry;
            if (name.empty() || hostAddress)
                return false;
            return host == name ||
                (host.size() > name.size() && host.ends_with(name) && host[host.size() - name.size() - 1u] == '.');
        }
    }

    std::vector<std::string> bypassEntriesOf(std::string_view noProxy)
    {
        std::vector<std::string> entries{};
        while (!noProxy.empty())
        {
            const auto comma = noProxy.find(',');
            const auto entry = trimmed(noProxy.substr(0, comma));
            if (!entry.empty())
                entries.emplace_back(entry);
            noProxy = comma == std::string_view::npos ? std::string_view{} : noProxy.substr(comma + 1);
        }
        return entries;
    }

    bool bypasses(std::vector<std::string> const& entries, std::string_view host)
    {
        const auto normalizedHost = normalized(host);
        const auto hostAddress = addressOf(normalizedHost);
        return std::ranges::any_of(
            entries,
            [&](std::string const& entry)
            {
                const auto normalizedEntry = normalized(trimmed(entry));
                return normalizedEntry == "*" || matches(normalizedEntry, normalizedHost, hostAddress);
            }
        );
    }
}
