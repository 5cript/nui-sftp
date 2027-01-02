#pragma once

#include <frontend/app_demo/file_tree.hpp>
#include <frontend/app_demo/transfer_queue.hpp>

#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /** @brief What the simulated backend saw, the steps on the page are checked off by it. */
    enum class Milestone
    {
        Connected,
        UploadedFile,
        RanCommand,
        CopiedOnServer,
        OpenedDocument,
        ComparedFolders,
    };

    using Reply = std::function<void(nlohmann::json const&)>;

    /**
     * @brief What the parts of the simulated backend share: both computers, the time and the way to the app.
     */
    struct World
    {
        FileTree local;
        FileTree remote;
        /** @brief Gives the Unix time in seconds. */
        std::function<std::int64_t()> clock{};
        /** @brief Calls a function of the app by its name. */
        std::function<void(std::string const&, nlohmann::json const&)> emit{};
        /** @brief Runs something later. */
        std::function<void(std::chrono::milliseconds, std::function<void()>)> later{};
        std::function<void(Milestone)> reached{};
        /** @brief Told about every local file that got other content. */
        std::function<void(std::string const&)> localFileChanged{};

        std::uint64_t idCount{0u};

        std::string newId();
    };

    nlohmann::json succeeded();
    nlohmann::json failed(std::string const& message);

    /**
     * @brief The entry of a queue for every file below an item that is copied between or within the computers.
     *
     * @param source The path of the item in its tree.
     * @param destination Where the item ends up, not the folder that gets it.
     */
    std::vector<TransferQueue::Entry> copyEntries(
        FileTree const& from,
        std::string const& source,
        FileTree& to,
        std::string const& destination,
        std::function<std::int64_t()> const& clock
    );

    /**
     * @brief A name next to the path that is free, like the app names a copy in the same folder.
     */
    std::string freeCopyPath(FileTree const& tree, std::string const& path);

    std::optional<Paths::LocalPath> localPathOf(std::string const& path);
    std::optional<Paths::RemotePath> remotePathOf(std::string const& path);

    /** @brief A number of the app, which sends 64 bit numbers in two halves. */
    std::uint64_t numberOf(nlohmann::json const& value);
}
