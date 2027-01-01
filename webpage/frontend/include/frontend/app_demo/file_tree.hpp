#pragma once

#include <shared_data/directory_entry.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief A file or a directory of a simulated machine. Large files have a size and no content.
     */
    struct FileNode
    {
        std::string name{};
        bool isDirectory{false};
        std::uint64_t size{0};
        /** @brief Unix time of the last change, in seconds. */
        std::int64_t modified{0};
        std::uint32_t permissions{0644};
        /** @brief What the file holds, empty for files that only have a size. */
        std::optional<std::string> content{};
        /** @brief Sorted by name. */
        std::vector<FileNode> children{};

        FileNode const* child(std::string_view childName) const;
        FileNode* child(std::string_view childName);

        /**
         * @brief Adds a child, one of the same name is replaced.
         */
        FileNode& put(FileNode node);

        /**
         * @brief The bytes of all files below, or of the file itself.
         */
        std::uint64_t totalSize() const;

        /**
         * @brief How many files and directories are below this one.
         */
        std::size_t entryCount() const;
    };

    /**
     * @brief Resolves "." and ".." and doubled slashes of an absolute path.
     */
    std::string normalPath(std::string_view path);
    std::string joinPath(std::string_view directory, std::string_view name);
    std::string parentPath(std::string_view path);
    std::string fileName(std::string_view path);

    /**
     * @brief The files of one simulated machine.
     */
    class FileTree
    {
      public:
        /**
         * @param owner The user and the group every file belongs to.
         */
        explicit FileTree(std::string owner);

        std::string const& owner() const;

        FileNode const* find(std::string_view path) const;
        FileNode* find(std::string_view path);
        bool exists(std::string_view path) const;

        /**
         * @brief Creates a directory and the missing ones above it.
         *
         * @return nullptr when a file is in the way.
         */
        FileNode* makeDirectories(std::string_view path, std::int64_t now);

        /**
         * @brief Puts a file or a whole directory at a path, what is there is replaced. Missing parents are created.
         *
         * @param path Where it goes, its last segment becomes the name.
         * @return nullptr when a file is in the way.
         */
        FileNode* place(std::string_view path, FileNode node, std::int64_t now);

        /**
         * @brief Writes a file with content.
         */
        FileNode* write(std::string_view path, std::string content, std::int64_t now);

        bool remove(std::string_view path);

        /**
         * @brief Moves an item. Does nothing when the target exists or the source does not.
         */
        bool rename(std::string_view from, std::string_view to, std::int64_t now);

        /**
         * @brief The entry of an item as the backend of the app reports it.
         *
         * @param withTypeBits Servers report the kind of an item in its permissions, the local side does not.
         */
        SharedData::DirectoryEntry entryOf(FileNode const& node, bool withTypeBits) const;

        /**
         * @brief The content of a file. A file that only has a size gets bytes made from its name, they start like a
         *        file of its kind.
         */
        static std::string bytesOf(FileNode const& node);

      private:
        std::string owner_;
        FileNode root_;
    };
}
