#include <frontend/app_demo/world.hpp>

#include <fmt/format.h>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        void collect(
            FileNode const& node,
            FileTree& to,
            std::string const& destination,
            std::function<std::int64_t()> const& clock,
            std::vector<TransferQueue::Entry>& entries
        )
        {
            if (!node.isDirectory)
            {
                entries.push_back({
                    .shownPath = destination,
                    .size = node.size,
                    .apply = [&to, destination, clock, copied = node]()
                    {
                        to.place(destination, copied, clock());
                    },
                });
                return;
            }
            if (node.children.empty())
            {
                entries.push_back({
                    .shownPath = destination,
                    .apply = [&to, destination, clock]()
                    {
                        to.makeDirectories(destination, clock());
                    },
                });
            }
            for (auto const& child : node.children)
                collect(child, to, joinPath(destination, child.name), clock, entries);
        }
    }

    std::string World::newId()
    {
        return fmt::format("5e55100a-0000-4000-8000-{:012x}", ++idCount);
    }

    nlohmann::json succeeded()
    {
        return {{"success", true}};
    }

    nlohmann::json failed(std::string const& message)
    {
        return {{"success", false}, {"error", message}};
    }

    std::vector<TransferQueue::Entry> copyEntries(
        FileTree const& from,
        std::string const& source,
        FileTree& to,
        std::string const& destination,
        std::function<std::int64_t()> const& clock
    )
    {
        std::vector<TransferQueue::Entry> entries{};
        if (auto const* const node = from.find(source); node != nullptr)
            collect(*node, to, destination, clock, entries);
        return entries;
    }

    std::string freeCopyPath(FileTree const& tree, std::string const& path)
    {
        constexpr int maximumAttempts = 1000;
        const auto name = fileName(path);
        auto const* const node = tree.find(path);
        const auto dot = node != nullptr && node->isDirectory ? std::string::npos : name.rfind('.');
        const auto stem = dot == 0u ? name : name.substr(0u, dot);
        const auto extension = name.substr(stem.size());
        for (int number = 1; number <= maximumAttempts; ++number)
        {
            const auto suffix = number == 1 ? std::string{" (copy)"} : fmt::format(" (copy {})", number);
            auto candidate = joinPath(parentPath(path), stem + suffix + extension);
            if (!tree.exists(candidate))
                return candidate;
        }
        return path;
    }

    std::optional<Paths::LocalPath> localPathOf(std::string const& path)
    {
        auto made = Paths::LocalPath::fromUtf8(path);
        return made ? std::optional{*std::move(made)} : std::nullopt;
    }

    std::optional<Paths::RemotePath> remotePathOf(std::string const& path)
    {
        auto made = Paths::RemotePath::make(path);
        return made ? std::optional{*std::move(made)} : std::nullopt;
    }

    std::uint64_t numberOf(nlohmann::json const& value)
    {
        if (!value.is_object())
            return value.is_number() ? value.get<std::uint64_t>() : 0u;
        return value.at("_u64_hi").get<std::uint64_t>() << 32u | value.at("_u64_lo").get<std::uint64_t>();
    }
}
