#include <frontend/app_demo/file_tree.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr std::uint32_t directoryBits = 0040000u;
        constexpr std::uint32_t regularFileBits = 0100000u;
        constexpr std::uint64_t directorySize = 4096u;

        std::vector<std::string_view> segmentsOf(std::string_view path)
        {
            std::vector<std::string_view> segments{};
            std::size_t begin = 0u;
            while (begin < path.size())
            {
                const auto end = std::min(path.find('/', begin), path.size());
                if (end != begin)
                    segments.push_back(path.substr(begin, end - begin));
                begin = end + 1u;
            }
            return segments;
        }

        template <typename Children>
        auto lowerBound(Children& children, std::string_view name)
        {
            return std::ranges::lower_bound(
                children,
                name,
                {},
                [](FileNode const& node) -> std::string_view
                {
                    return node.name;
                }
            );
        }

        /** @brief How files of a kind begin, so that the hex view shows the familiar first bytes. */
        struct Signature
        {
            std::string_view extension;
            std::string_view bytes;
        };

        using namespace std::string_view_literals;
        constexpr std::array signatures{
            Signature{".zip", "PK\x03\x04\x14\x00\x00\x00\x08\x00"sv},
            Signature{".jpg", "\xFF\xD8\xFF\xE0\x00\x10JFIF\x00\x01\x01\x00"sv},
            Signature{".png", "\x89PNG\r\n\x1A\n\x00\x00\x00\rIHDR"sv},
            Signature{
                ".mp4",
                "\x00\x00\x00\x20"
                "ftypisom\x00\x00\x02\x00isomiso2avc1mp41"sv
            },
            Signature{".gz", "\x1F\x8B\x08\x00"sv},
            Signature{".woff2", "wOF2\x00\x01\x00\x00"sv},
        };
    }

    FileNode const* FileNode::child(std::string_view childName) const
    {
        const auto position = lowerBound(children, childName);
        return position != children.end() && position->name == childName ? &*position : nullptr;
    }

    FileNode* FileNode::child(std::string_view childName)
    {
        return const_cast<FileNode*>(std::as_const(*this).child(childName));
    }

    FileNode& FileNode::put(FileNode node)
    {
        const auto position = lowerBound(children, node.name);
        if (position != children.end() && position->name == node.name)
        {
            *position = std::move(node);
            return *position;
        }
        return *children.insert(position, std::move(node));
    }

    std::uint64_t FileNode::totalSize() const
    {
        if (!isDirectory)
            return size;
        std::uint64_t total = 0u;
        for (auto const& each : children)
            total += each.totalSize();
        return total;
    }

    std::size_t FileNode::entryCount() const
    {
        std::size_t count = children.size();
        for (auto const& each : children)
            count += each.entryCount();
        return count;
    }

    std::string normalPath(std::string_view path)
    {
        std::vector<std::string_view> kept{};
        for (auto const& segment : segmentsOf(path))
        {
            if (segment == ".")
                continue;
            if (segment != "..")
                kept.push_back(segment);
            else if (!kept.empty())
                kept.pop_back();
        }
        std::string result{};
        for (auto const& segment : kept)
            result.append("/").append(segment);
        return result.empty() ? "/" : result;
    }

    std::string joinPath(std::string_view directory, std::string_view name)
    {
        if (name.starts_with('/'))
            return normalPath(name);
        return normalPath(std::string{directory} + "/" + std::string{name});
    }

    std::string parentPath(std::string_view path)
    {
        const auto normal = normalPath(path);
        const auto slash = normal.rfind('/');
        return slash == 0u ? "/" : normal.substr(0u, slash);
    }

    std::string fileName(std::string_view path)
    {
        const auto normal = normalPath(path);
        return normal.substr(normal.rfind('/') + 1u);
    }

    FileTree::FileTree(std::string owner)
        : owner_{std::move(owner)}
        , root_{.isDirectory = true, .size = directorySize, .permissions = 0755}
    {}

    std::string const& FileTree::owner() const
    {
        return owner_;
    }

    FileNode const* FileTree::find(std::string_view path) const
    {
        const auto normal = normalPath(path);
        FileNode const* node = &root_;
        for (auto const& segment : segmentsOf(normal))
        {
            node = node->child(segment);
            if (node == nullptr)
                return nullptr;
        }
        return node;
    }

    FileNode* FileTree::find(std::string_view path)
    {
        return const_cast<FileNode*>(std::as_const(*this).find(path));
    }

    bool FileTree::exists(std::string_view path) const
    {
        return find(path) != nullptr;
    }

    FileNode* FileTree::makeDirectories(std::string_view path, std::int64_t now)
    {
        const auto normal = normalPath(path);
        FileNode* node = &root_;
        for (auto const& segment : segmentsOf(normal))
        {
            auto* next = node->child(segment);
            if (next == nullptr)
            {
                node->modified = now;
                next = &node->put({
                    .name = std::string{segment},
                    .isDirectory = true,
                    .size = directorySize,
                    .modified = now,
                    .permissions = 0755,
                });
            }
            if (!next->isDirectory)
                return nullptr;
            node = next;
        }
        return node;
    }

    FileNode* FileTree::place(std::string_view path, FileNode node, std::int64_t now)
    {
        auto* const parent = makeDirectories(parentPath(path), now);
        if (parent == nullptr)
            return nullptr;
        parent->modified = now;
        node.name = fileName(path);
        return &parent->put(std::move(node));
    }

    FileNode* FileTree::write(std::string_view path, std::string content, std::int64_t now)
    {
        const auto size = content.size();
        return place(path, {.size = size, .modified = now, .content = std::move(content)}, now);
    }

    bool FileTree::remove(std::string_view path)
    {
        auto* const parent = find(parentPath(path));
        if (parent == nullptr)
            return false;
        const auto name = fileName(path);
        return std::erase_if(
                   parent->children,
                   [&name](FileNode const& node)
                   {
                       return node.name == name;
                   }
               ) != 0u;
    }

    bool FileTree::rename(std::string_view from, std::string_view to, std::int64_t now)
    {
        auto const* const source = find(from);
        if (source == nullptr || exists(to) || (normalPath(to) + "/").starts_with(normalPath(from) + "/"))
            return false;
        auto moved = *source;
        remove(from);
        return place(to, std::move(moved), now) != nullptr;
    }

    SharedData::DirectoryEntry FileTree::entryOf(FileNode const& node, bool withTypeBits) const
    {
        constexpr std::uint32_t userId = 1000u;
        const auto typeBits = node.isDirectory ? directoryBits : regularFileBits;
        return {
            .name = node.name,
            .type = node.isDirectory ? SharedData::FileType::Directory : SharedData::FileType::Regular,
            .size = node.size,
            .uid = userId,
            .gid = userId,
            .owner = owner_,
            .group = owner_,
            .permissions = static_cast<std::filesystem::perms>(node.permissions | (withTypeBits ? typeBits : 0u)),
            .atime = static_cast<std::uint64_t>(node.modified),
            .mtime = static_cast<std::uint64_t>(node.modified),
        };
    }

    std::string FileTree::bytesOf(FileNode const& node)
    {
        if (node.content)
            return *node.content;
        std::string bytes{};
        const auto signature = std::ranges::find_if(
            signatures,
            [&node](Signature const& each)
            {
                return node.name.ends_with(each.extension);
            }
        );
        if (signature != signatures.end())
            bytes = signature->bytes;
        bytes.reserve(node.size);
        // A linear congruential generator, the bytes only have to look compressed and to stay the same.
        std::uint32_t state = 2166136261u;
        for (const auto letter : node.name)
            state = (state ^ static_cast<unsigned char>(letter)) * 16777619u;
        while (bytes.size() < node.size)
        {
            state = state * 1664525u + 1013904223u;
            bytes.push_back(static_cast<char>(state >> 24u));
        }
        bytes.resize(node.size);
        return bytes;
    }
}
