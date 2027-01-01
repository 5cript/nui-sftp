#include <frontend/app_demo/demo_data.hpp>
#include <frontend/app_demo/simulated_session.hpp>

#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/sync/sync_execution.hpp>

#include <nui/base64/base64.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        using SharedData::OperationAdded;
        using SharedData::OperationMode;
        using SharedData::OperationType;
        using ProgressKind = TransferQueue::ProgressKind;

        constexpr double uploadRate = 21.5e6;
        constexpr double downloadRate = 32.0e6;
        /** @brief Copies within the server do not pass the network. */
        constexpr double copyRate = 48.0e6;
        constexpr double archiveRate = 12.0e6;
        constexpr double deleteRate = 1.0e6;
        /** @brief What gzip leaves of photos, and of everything else that is packed already. */
        constexpr double archiveRatio = 0.97;

        constexpr std::chrono::milliseconds watchUploadDuration{900};

        nlohmann::json toJson(auto const& described)
        {
            nlohmann::json json{};
            SharedData::to_json(json, described);
            return json;
        }

        std::string textAt(nlohmann::json const& arguments, std::size_t index)
        {
            return index < arguments.size() && arguments[index].is_string()
                ? arguments[index].get<std::string>()
                : std::string{};
        }

        /** @brief Modes come as their name within requests and as a number among the arguments of a call. */
        OperationMode modeOf(nlohmann::json const& value)
        {
            const auto isPrioritized = value == "PriorityQueued" || value == 1;
            return isPrioritized ? OperationMode::PriorityQueued : OperationMode::Queued;
        }

        std::string commonParent(std::vector<std::string> const& paths)
        {
            if (paths.empty())
                return "/";
            auto parent = parentPath(paths.front());
            for (auto const& path : paths)
            {
                while (parent != "/" && !path.starts_with(parent + "/"))
                    parent = parentPath(parent);
            }
            return parent;
        }

        void append(std::vector<TransferQueue::Entry>& entries, std::vector<TransferQueue::Entry> added)
        {
            std::ranges::move(added, std::back_inserter(entries));
        }
    }

    SimulatedSession::SimulatedSession(World& world, std::string id)
        : world_{&world}
        , id_{std::move(id)}
        , queue_{
              [this](std::string const& event, nlohmann::json const& payload)
              {
                  world_->emit(fmt::format("OperationQueue::{}::{}", id_, event), payload);
              },
              world.clock,
          }
    {}

    bool SimulatedSession::call(
        std::string_view scope,
        std::string_view name,
        nlohmann::json const& arguments,
        Reply const& reply
    )
    {
        if (scope == "OperationQueue")
            return callQueue(name, arguments, reply);
        if (scope == "FileTracker")
            return callTracker(name, arguments, reply);
        constexpr std::string_view channelPrefix{"Channel::"};
        constexpr std::string_view filePrefix{"sftp::"};
        if (name.starts_with(channelPrefix))
            return callChannel(name.substr(channelPrefix.size()), arguments, reply);
        if (!name.starts_with(filePrefix))
            return false;
        const auto fileCall = name.substr(filePrefix.size());
        return callFiles(fileCall, arguments, reply) || callTransfers(fileCall, arguments, reply) ||
            callComparison(fileCall, arguments, reply);
    }

    void SimulatedSession::advance(std::chrono::milliseconds passed)
    {
        queue_.advance(passed);
        for (auto const& [channelId, shell] : terminals_)
            sendOutput(channelId, shell->advance(passed));
    }

    bool SimulatedSession::isTerminalBusy() const
    {
        return std::ranges::any_of(
            terminals_,
            [](auto const& terminal)
            {
                return terminal.second->isBusy();
            }
        );
    }

    bool SimulatedSession::callChannel(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "create")
        {
            const auto channelId = world_->newId();
            if (!arguments.at(0).value("fileMode", false))
            {
                auto shell = std::make_unique<Shell>(
                    world_->remote,
                    Shell::Account{.user = remoteUser, .host = remoteHost, .home = remoteHome},
                    world_->clock
                );
                shell->onCommand = [this](std::string const&)
                {
                    world_->reached(Milestone::RanCommand);
                };
                terminals_[channelId] = std::move(shell);
            }
            reply({{"id", channelId}});
            return true;
        }

        const auto channelId = textAt(arguments, 0u);
        const auto terminal = terminals_.find(channelId);
        reply(succeeded());
        if (terminal == terminals_.end())
            return true;
        auto& shell = *terminal->second;
        if (name == "startReading")
            sendOutput(channelId, shell.start());
        else if (name == "write")
            sendOutput(channelId, shell.input(Nui::base64Decode(textAt(arguments, 1u))));
        else if (name == "ptyResize")
            shell.columns(arguments.at(1).get<std::size_t>());

        const auto hasEnded = shell.hasEnded();
        if (hasEnded || name == "close")
            terminals_.erase(terminal);
        if (hasEnded)
            world_->emit(fmt::format("sshTerminalOnExit_{}", channelId), nlohmann::json::object());
        return true;
    }

    void SimulatedSession::sendOutput(std::string const& channelId, std::string const& output)
    {
        if (output.empty())
            return;
        world_->emit(
            fmt::format("sshTerminalStdout_{}", channelId),
            {{"sessionId", id_}, {"channelId", channelId}, {"data", Nui::base64Encode(output)}}
        );
    }

    nlohmann::json SimulatedSession::listing(std::string const& path) const
    {
        auto const& tree = world_->remote;
        auto const* const node = tree.find(path);
        if (node == nullptr || !node->isDirectory)
            return {{"error", fmt::format("SFTP error 'no such file' (#2): {}", path)}};
        auto entries = nlohmann::json::array();
        const auto add = [&entries, &tree](FileNode const& added, std::string const& name)
        {
            auto entry = nlohmann::json(tree.entryOf(added, true));
            entry["name"] = name;
            entries.push_back(std::move(entry));
        };
        add(*node, ".");
        add(*tree.find(parentPath(path)), "..");
        for (auto const& child : node->children)
            add(child, child.name);
        return {{"entries", std::move(entries)}};
    }

    bool SimulatedSession::callFiles(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        auto& tree = world_->remote;
        const auto now = world_->clock();
        const auto path = textAt(arguments, 1u);
        if (name == "homeDirectory")
            reply({{"path", remoteHome}});
        else if (name == "capabilities")
            reply({
                {"success", true},
                {"capabilities",
                    {
                        {"probeEntries", true},
                        {"serverSideCopy", true},
                        {"setModificationTime", true},
                        {"symlinks", true},
                    }},
            });
        else if (name == "userDirectories")
        {
            auto directories = nlohmann::json::array();
            for (
                auto const& [kind, folder] :
                {std::pair{"DESKTOP", "Desktop"}, {"DOWNLOAD", "Downloads"}, {"DOCUMENTS", "Documents"}}
            )
                directories.push_back({{"name", kind}, {"path", joinPath(path, folder)}});
            reply({{"directories", std::move(directories)}});
        }
        else if (name == "listDirectory")
            reply(listing(path));
        else if (name == "createDirectory" || name == "createFile")
        {
            if (tree.exists(path))
                reply(failed(fmt::format("'{}' already exists", path)));
            else
            {
                if (name == "createFile")
                    tree.write(path, {}, now);
                else
                    tree.makeDirectories(path, now);
                reply(succeeded());
            }
        }
        else if (name == "rename")
        {
            const auto target = textAt(arguments, 2u);
            if (arguments.size() > 3u && arguments[3u] == true)
                tree.remove(target);
            reply(tree.rename(path, target, now) ? succeeded() : failed(fmt::format("'{}' cannot be renamed", path)));
        }
        else if (name == "existsBatch")
        {
            std::vector<bool> exists{};
            for (auto const& each : arguments.at(1))
                exists.push_back(tree.exists(each.get<std::string>()));
            reply({{"success", true}, {"exists", exists}});
        }
        else if (name == "preDeleteChecks")
        {
            auto filled = nlohmann::json::array();
            for (auto const& each : arguments.at(1))
            {
                if (auto const* const node = tree.find(each.get<std::string>()); node && !node->children.empty())
                    filled.push_back(each);
            }
            reply({{"success", true}, {"nonEmptyDirectories", std::move(filled)}});
        }
        else if (name == "stat")
        {
            auto const* const node = tree.find(path);
            if (node == nullptr)
                reply({{"error", fmt::format("SFTP error 'no such file' (#2): {}", path)}});
            else
            {
                auto entry = nlohmann::json(tree.entryOf(*node, true));
                entry["success"] = true;
                entry["entry"] = nlohmann::json(tree.entryOf(*node, true));
                reply(entry);
            }
        }
        else if (name == "continueKept")
            reply(
                queue_.continueKept(path) ? succeeded() : nlohmann::json{{"error", "Nothing was kept of this transfer"}}
            );
        else if (name == "discardKept")
        {
            reply(succeeded());
            for (auto const& operationId : arguments.at(1))
                queue_.discardKept(operationId.get<std::string>());
        }
        else
            return false;
        return true;
    }

    bool SimulatedSession::callTransfers(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "addUpload" || name == "addDownload")
            addSingle(name == "addUpload", arguments);
        else if (name == "addBulkUpload" || name == "addBulkDownload")
        {
            const auto enqueued = addBulk(name == "addBulkUpload", arguments);
            reply({{"success", true}, {"enqueued", enqueued}});
            return true;
        }
        else if (name == "addBulkDelete")
        {
            addDelete(arguments);
            reply({{"success", true}, {"enqueued", 1}});
            return true;
        }
        else if (name == "addCopy")
            addCopy(arguments);
        else if (name == "addArchiveUpload" || name == "addArchiveDownload")
            addArchive(name == "addArchiveUpload", arguments);
        else if (name == "addRename" || name == "queuedRemove")
            addRename(arguments);
        else
            return false;
        reply(succeeded());
        return true;
    }

    void SimulatedSession::addSingle(bool isUpload, nlohmann::json const& arguments)
    {
        const auto source = textAt(arguments, 2u);
        const auto destination = textAt(arguments, 3u);
        auto& from = isUpload ? world_->local : world_->remote;
        auto& to = isUpload ? world_->remote : world_->local;
        auto entries = copyEntries(from, source, to, destination, world_->clock);
        std::uint64_t size = 0u;
        for (auto const& entry : entries)
            size += entry.size;
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(textAt(arguments, 1u)),
                    .type = isUpload ? OperationType::Upload : OperationType::Download,
                    .mode = modeOf(arguments.size() > 8u ? arguments[8u] : nlohmann::json{}),
                    .insertRefresh = true,
                    .totalBytes = size,
                    .localPath = localPathOf(isUpload ? source : destination),
                    .remotePath = remotePathOf(isUpload ? destination : source),
                    .allowOverwrite = arguments.size() > 4u && arguments[4u] == true,
                    .canKeepPartialFiles = true,
                },
            .entries = std::move(entries),
            .progressKind = ProgressKind::Single,
            .progressEvent = isUpload ? "onUploadProgress" : "onDownloadProgress",
            .bytesPerSecond = isUpload ? uploadRate : downloadRate,
            .onEnd = [this, isUpload](bool hasArrived)
            {
                if (isUpload && hasArrived)
                    world_->reached(Milestone::UploadedFile);
            },
        });
    }

    std::size_t SimulatedSession::addBulk(bool isUpload, nlohmann::json const& arguments)
    {
        auto const& operationIds = arguments.at(1);
        auto const& request = arguments.at(2);
        auto& from = isUpload ? world_->local : world_->remote;
        auto& to = isUpload ? world_->remote : world_->local;
        const auto mode = modeOf(request.value("mode", nlohmann::json{}));

        const auto add =
            [&](std::string const& operationId,
                std::string const& source,
                std::string const& destination,
                std::vector<TransferQueue::Entry> entries,
                bool isScanned)
        {
            std::string scanEvent{};
            if (isScanned)
                scanEvent = isUpload ? "onLocalScanProgress" : "onScanProgress";
            queue_.add({
                .added =
                    {
                        .operationId = Ids::makeOperationId(operationId),
                        .type = isUpload ? OperationType::BulkUpload : OperationType::BulkDownload,
                        .mode = mode,
                        .insertRefresh = true,
                        .localPath = localPathOf(isUpload ? source : destination),
                        .remotePath = remotePathOf(isUpload ? destination : source),
                        .scanPhase = isScanned,
                        .canKeepPartialFiles = true,
                    },
                .entries = std::move(entries),
                .progressKind = ProgressKind::Bulk,
                .progressEvent = isUpload ? "onBulkUploadProgress" : "onBulkDownloadProgress",
                .scanEvent = std::move(scanEvent),
                .bytesPerSecond = isUpload ? uploadRate : downloadRate,
                .onEnd = [this, isUpload](bool hasArrived)
                {
                    if (isUpload && hasArrived)
                        world_->reached(Milestone::UploadedFile);
                },
            });
        };

        std::size_t enqueued = 0u;
        std::vector<TransferQueue::Entry> files{};
        std::vector<std::string> sources{};
        std::vector<std::string> destinations{};
        auto const& entries = request.at("entries");
        for (std::size_t index = 0u; index != entries.size(); ++index)
        {
            const auto source = entries[index].at("source").get<std::string>();
            const auto destination = entries[index].at("destination").get<std::string>();
            auto copied = copyEntries(from, source, to, destination, world_->clock);
            if (entries[index].at("isDirectory") == true && entries[index].value("withoutContent", false) == false)
            {
                add(operationIds.at(index).get<std::string>(), source, destination, std::move(copied), true);
                ++enqueued;
                continue;
            }
            append(files, std::move(copied));
            sources.push_back(source);
            destinations.push_back(destination);
        }
        if (files.empty())
            return enqueued;
        add(operationIds.back().get<std::string>(),
            commonParent(sources),
            commonParent(destinations),
            std::move(files),
            false);
        return enqueued + sources.size();
    }

    void SimulatedSession::addDelete(nlohmann::json const& arguments)
    {
        auto const& request = arguments.at(2);
        std::vector<TransferQueue::Entry> entries{};
        std::vector<std::string> targets{};
        for (auto const& entry : request.at("entries"))
        {
            auto path = entry.at("target").get<std::string>();
            targets.push_back(path);
            entries.push_back({
                .shownPath = path,
                .apply = [this, path]()
                {
                    world_->remote.remove(path);
                },
            });
        }
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(textAt(arguments, 1u)),
                    .type = OperationType::BulkDelete,
                    .mode = modeOf(request.value("mode", nlohmann::json{})),
                    .insertRefresh = true,
                    .remotePath = remotePathOf(targets.size() == 1u ? targets.front() : commonParent(targets)),
                    .scanPhase = true,
                },
            .entries = std::move(entries),
            .progressKind = ProgressKind::Items,
            .progressEvent = "onDeleteProgress",
            .scanEvent = "onScanProgress",
            .bytesPerSecond = deleteRate,
        });
    }

    void SimulatedSession::addCopy(nlohmann::json const& arguments)
    {
        auto const& request = arguments.at(2);
        const auto isMove = request.at("move") == true;
        std::vector<TransferQueue::Entry> entries{};
        std::vector<std::string> sources{};
        std::vector<std::string> destinations{};
        for (auto const& entry : request.at("entries"))
        {
            const auto source = entry.at("source").get<std::string>();
            auto destination = entry.at("destination").get<std::string>();
            if (!isMove && source == destination)
                destination = freeCopyPath(world_->remote, source);
            append(entries, copyEntries(world_->remote, source, world_->remote, destination, world_->clock));
            sources.push_back(source);
            destinations.push_back(destination);
        }
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(textAt(arguments, 1u)),
                    .type = isMove ? OperationType::RemoteMove : OperationType::RemoteCopy,
                    .insertRefresh = true,
                    .source = remotePathOf(commonParent(sources)),
                    .destination = remotePathOf(commonParent(destinations)),
                    .scanPhase = true,
                },
            .entries = std::move(entries),
            .progressKind = ProgressKind::Bulk,
            .progressEvent = "onRemoteCopyProgress",
            .scanEvent = "onScanProgress",
            .bytesPerSecond = copyRate,
            .onEnd = [this, isMove, sources = std::move(sources)](bool hasArrived)
            {
                if (!hasArrived)
                    return;
                for (auto const& source : sources)
                {
                    if (isMove)
                        world_->remote.remove(source);
                }
                if (!isMove)
                    world_->reached(Milestone::CopiedOnServer);
            },
        });
    }

    void SimulatedSession::addArchive(bool isUpload, nlohmann::json const& arguments)
    {
        auto& from = isUpload ? world_->local : world_->remote;
        auto& to = isUpload ? world_->remote : world_->local;
        const auto archive = textAt(arguments, 3u);
        // The roots of a download come as text, with the listing entry of each.
        const auto roots =
            arguments.at(2).is_string() ? nlohmann::json::parse(arguments.at(2).get<std::string>()) : arguments.at(2);
        std::uint64_t size = 0u;
        for (auto const& root : roots)
        {
            auto const* const node = from.find((root.is_string() ? root : root.at("path")).get<std::string>());
            size += node == nullptr ? 0u : node->totalSize();
        }
        const auto packedSize = static_cast<std::uint64_t>(static_cast<double>(size) * archiveRatio) + 512u;
        std::vector<TransferQueue::Entry> entries{{
            .shownPath = archive,
            .size = size,
            .apply = [this, &to, archive, packedSize]()
            {
                const auto now = world_->clock();
                to.place(archive, {.size = packedSize, .modified = now}, now);
            },
        }};
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(textAt(arguments, 1u)),
                    .type = isUpload ? OperationType::ArchiveUpload : OperationType::ArchiveDownload,
                    .mode = modeOf(arguments.size() > 8u ? arguments[8u] : nlohmann::json{}),
                    .insertRefresh = true,
                    .totalBytes = 0u,
                    .localPath = isUpload ? std::nullopt : localPathOf(archive),
                    .remotePath = isUpload ? remotePathOf(archive) : std::nullopt,
                    .scanPhase = true,
                },
            .entries = std::move(entries),
            .progressKind = ProgressKind::Single,
            .progressEvent = isUpload ? "onArchiveUploadProgress" : "onArchiveDownloadProgress",
            .scanEvent = isUpload ? "onLocalScanProgress" : "onScanProgress",
            .bytesPerSecond = archiveRate,
        });
    }

    void SimulatedSession::addRename(nlohmann::json const& arguments)
    {
        const auto source = textAt(arguments, 2u);
        const auto destination = textAt(arguments, 3u);
        const auto isRename = !destination.empty();
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(textAt(arguments, 1u)),
                    .type = isRename ? OperationType::Rename : OperationType::Delete,
                    .insertRefresh = true,
                    .remotePath = isRename ? std::nullopt : remotePathOf(source),
                    .source = isRename ? remotePathOf(source) : std::nullopt,
                    .destination = isRename ? remotePathOf(destination) : std::nullopt,
                },
            .entries = {{
                .shownPath = source,
                .apply =
                    [this, source, destination, isRename]()
                {
                    if (isRename)
                        world_->remote.rename(source, destination, world_->clock());
                    else
                        world_->remote.remove(source);
                },
            }},
            .progressKind = ProgressKind::None,
            .bytesPerSecond = deleteRate,
        });
    }

    bool SimulatedSession::callComparison(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "openSyncSession")
        {
            openComparison(arguments);
            reply(succeeded());
            return true;
        }
        if (name == "executeSyncSelection")
        {
            reply(executeComparison(arguments.at(1)));
            return true;
        }
        const auto comparisonId = textAt(arguments, 0u);
        const auto comparison = comparisons_.find(comparisonId);
        if (name == "closeSyncSession" || name == "cancelSyncDiff")
        {
            if (comparison != comparisons_.end() && name == "closeSyncSession")
                comparisons_.erase(comparison);
            reply(succeeded());
            return true;
        }
        if (name != "recomputeSyncDiff" && name != "loadSyncDiffChildren")
            return false;
        if (comparison == comparisons_.end())
        {
            reply({{"error", "The comparison is closed"}});
            return true;
        }
        if (name == "loadSyncDiffChildren")
        {
            const auto section = nlohmann::json(arguments.at(1)).get<SharedData::Sync::DiffSection>();
            auto children = nlohmann::json::array();
            for (auto const& child : comparison->second->children(section, textAt(arguments, 2u)))
                children.push_back(child);
            reply(children);
            return true;
        }
        SharedData::Sync::DiffOptions options{};
        SharedData::from_json(arguments.at(1), options);
        const auto snapshot =
            comparison->second->recompute(options, arguments.at(2).get<SharedData::Sync::LoadedParents>());
        world_->emit(
            fmt::format("OperationQueue::{}::onSyncDiffProgress", id_),
            nlohmann::json::array({comparisonId, fmt::format("{}", snapshot.summary.entriesCompared)})
        );
        reply(snapshot);
        world_->reached(Milestone::ComparedFolders);
        return true;
    }

    void SimulatedSession::openComparison(nlohmann::json const& arguments)
    {
        const auto comparisonId = textAt(arguments, 1u);
        const auto remotePath = textAt(arguments, 4u);
        const auto localPath = textAt(arguments, 5u);
        for (const auto isLocal : {false, true})
        {
            auto const& path = isLocal ? localPath : remotePath;
            auto const* const node = (isLocal ? world_->local : world_->remote).find(path);
            TransferQueue::Scanned scanned{};
            if (node != nullptr)
                scanned = {.entries = node->entryCount(), .bytes = node->totalSize()};
            queue_.add({
                .added =
                    {
                        .operationId = Ids::makeOperationId(textAt(arguments, isLocal ? 3u : 2u)),
                        .type = isLocal ? OperationType::LocalScan : OperationType::Scan,
                        .mode = OperationMode::PriorityQueued,
                        .localPath = isLocal ? localPathOf(path) : std::nullopt,
                        .remotePath = isLocal ? std::nullopt : remotePathOf(path),
                    },
                .progressKind = ProgressKind::None,
                .scanEvent = isLocal ? "onLocalScanProgress" : "onScanProgress",
                .scanned = scanned,
                .onEnd = [this, comparisonId, localPath, remotePath, isLocal](bool hasArrived)
                {
                    auto const* const local = world_->local.find(localPath);
                    auto const* const remote = world_->remote.find(remotePath);
                    if (!hasArrived || local == nullptr || remote == nullptr)
                        return;
                    if (!comparisons_.contains(comparisonId))
                        comparisons_[comparisonId] = std::make_unique<Comparison>(
                            comparisonId,
                            Comparison::Folder{.path = localPath, .node = local},
                            Comparison::Folder{.path = remotePath, .node = remote}
                        );
                    world_->emit(
                        fmt::format("OperationQueue::{}::onSyncScanPhaseDone", id_),
                        nlohmann::json::array({comparisonId, isLocal})
                    );
                },
            });
        }
    }

    nlohmann::json SimulatedSession::executeComparison(nlohmann::json const& json)
    {
        using SharedData::Sync::Action;
        const auto request = json.get<SharedData::Sync::SyncExecutionRequest>();
        const auto comparison = comparisons_.find(request.syncSessionId.value());
        if (comparison == comparisons_.end())
            return {{"error", "The comparison is closed"}};
        auto const& localRoot = comparison->second->localPath();
        auto const& remoteRoot = comparison->second->remotePath();

        SharedData::Sync::SyncExecutionResult result{};
        std::vector<TransferQueue::Entry> uploads{};
        std::vector<TransferQueue::Entry> downloads{};
        std::vector<TransferQueue::Entry> remoteDeletes{};
        std::vector<TransferQueue::Entry> localDeletes{};
        const auto deletion = [](FileTree& tree, std::string const& path)
        {
            return TransferQueue::Entry{
                .shownPath = path,
                .apply = [&tree, path]()
                {
                    tree.remove(path);
                },
            };
        };
        for (auto const& planned : comparison->second->plan(request.section, request.relKeys))
        {
            const auto local = joinPath(localRoot, planned.relKey);
            const auto remote = joinPath(remoteRoot, planned.relKey);
            switch (planned.action)
            {
                case Action::Upload:
                    append(uploads, copyEntries(world_->local, local, world_->remote, remote, world_->clock));
                    result.uploads.push_back(planned.relKey);
                    break;
                case Action::Download:
                    append(downloads, copyEntries(world_->remote, remote, world_->local, local, world_->clock));
                    result.downloads.push_back(planned.relKey);
                    break;
                case Action::DeleteRemote:
                    remoteDeletes.push_back(deletion(world_->remote, remote));
                    result.remoteDeletes.push_back(planned.relKey);
                    result.remoteDeleteSources.push_back(planned.relKey);
                    break;
                case Action::DeleteLocal:
                    localDeletes.push_back(deletion(world_->local, local));
                    result.localDeletes.push_back(planned.relKey);
                    result.localDeleteSources.push_back(planned.relKey);
                    break;
                default:
                    break;
            }
        }

        const auto add =
            [&](Ids::OperationId const& operationId,
                OperationType type,
                std::vector<TransferQueue::Entry> entries,
                char const* progressEvent,
                double rate)
        {
            if (entries.empty())
                return;
            const auto isDeletion = type == OperationType::BulkDelete || type == OperationType::LocalDelete;
            queue_.add({
                .added =
                    {
                        .operationId = operationId,
                        .type = type,
                        .mode = request.mode,
                        .insertRefresh = true,
                        .localPath = type == OperationType::BulkDelete ? std::nullopt : localPathOf(localRoot),
                        .remotePath = type == OperationType::LocalDelete ? std::nullopt : remotePathOf(remoteRoot),
                        .canKeepPartialFiles = !isDeletion,
                    },
                .entries = std::move(entries),
                .progressKind = isDeletion ? ProgressKind::Items : ProgressKind::Bulk,
                .progressEvent = progressEvent,
                .bytesPerSecond = rate,
            });
        };
        add(request.uploadId, OperationType::BulkUpload, std::move(uploads), "onBulkUploadProgress", uploadRate);
        add(request.downloadId,
            OperationType::BulkDownload,
            std::move(downloads),
            "onBulkDownloadProgress",
            downloadRate);
        add(
            request.remoteDeleteId, OperationType::BulkDelete, std::move(remoteDeletes), "onDeleteProgress", deleteRate
        );
        add(request.localDeleteId, OperationType::LocalDelete, std::move(localDeletes), "onDeleteProgress", deleteRate);
        return result;
    }

    bool SimulatedSession::callQueue(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "pauseUnpause")
            queue_.pause(arguments.at(0) == true);
        else if (name == "setTransferRateLimits")
            queue_.limitRates(arguments.at(0) == true, arguments.at(1).get<int>(), arguments.at(2).get<int>());
        else if (name == "isPaused")
        {
            reply({{"success", true}, {"paused", queue_.isPaused()}});
            return true;
        }
        else if (name == "unsafeFastMode")
        {
            reply({{"success", true}, {"enabled", false}});
            return true;
        }
        else if (
            name != "setUnsafeFastMode" && name != "forgetKept" && name != "cancel" && name != "cancelAll" &&
            name != "moveOperation"
        )
            return false;
        reply(succeeded());
        if (name == "cancel")
            queue_.cancel(textAt(arguments, 0u), arguments.size() > 1u && arguments[1u] == true);
        else if (name == "cancelAll")
            queue_.cancelAll(textAt(arguments, 0u) == "Kept");
        else if (name == "forgetKept")
        {
            for (auto const& operationId : arguments.at(0))
                queue_.forgetKept(operationId.get<std::string>());
        }
        else if (name == "moveOperation")
            queue_.move(textAt(arguments, 0u), static_cast<std::size_t>(std::max(0, arguments.at(1).get<int>())));
        return true;
    }

    bool SimulatedSession::callTracker(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "listOrphanedCopies")
        {
            world_->emit(fmt::format("FileTracker::{}::onOrphanedCopies", id_), {{"copies", nlohmann::json::array()}});
            reply(succeeded());
            return true;
        }
        const auto first = textAt(arguments, 0u);
        const auto second = textAt(arguments, 1u);
        if (name == "checkUploadAndWatch")
        {
            reply({{"success", true}, {"item", first}, {"destination", joinPath(second, fileName(first))}});
            return true;
        }
        if (name == "open")
        {
            reply({{"error", "This page cannot start a local application"}});
            return true;
        }
        if (name == "uploadAndWatch")
        {
            auto const* const node = world_->local.find(first);
            const auto remotePath = remotePathOf(second);
            if (node == nullptr || !remotePath)
            {
                reply(failed(fmt::format("'{}' does not exist", first)));
                return true;
            }
            const auto watchId = world_->newId();
            auto& watch = watches_[watchId];
            watch.entry = {
                .watchId = Ids::makeWatchId(watchId),
                .name = fileName(first),
                .remotePath = *remotePath,
                .localPath = localPathOf(first),
                .isDirectory = node->isDirectory,
            };
            reply(succeeded());
            sendEntry(watch);
            sendProgress(watch);
            synchronizeWatch(watchId);
            return true;
        }

        const auto watch = watches_.find(first);
        if (name == "setOption" && watch != watches_.end())
        {
            SharedData::WatchOption option{};
            SharedData::from_json(arguments.at(1), option);
            watch->second.entry.options[option] = arguments.at(2) == true;
            sendEntry(watch->second);
        }
        else if (name == "stop" && watch != watches_.end())
        {
            watch->second.entry.stop = SharedData::WatchStop{
                .stoppedAt = static_cast<std::uint64_t>(world_->clock()),
            };
            sendEntry(watch->second);
        }
        else if (name == "removeStopped" || name == "removeAllStopped")
        {
            for (auto each = watches_.begin(); each != watches_.end();)
            {
                if (!each->second.entry.stop || (name == "removeStopped" && each->first != first))
                {
                    ++each;
                    continue;
                }
                world_->emit(fmt::format("FileTracker::{}::onEntryRemoved", id_), each->first);
                each = watches_.erase(each);
            }
        }
        reply(succeeded());
        return true;
    }

    void SimulatedSession::sendEntry(Watch const& watch)
    {
        world_->emit(fmt::format("FileTracker::{}::onEntry", id_), toJson(watch.entry));
    }

    void SimulatedSession::sendProgress(Watch const& watch)
    {
        world_->emit(
            fmt::format("FileTracker::{}::onWatchProgress", id_),
            toJson(SharedData::WatchProgress{.watchId = watch.entry.watchId, .lastSync = watch.lastSync})
        );
    }

    void SimulatedSession::synchronizeWatch(std::string const& watchId)
    {
        auto& watch = watches_.at(watchId);
        watch.entry.uploading = true;
        sendEntry(watch);
        world_->later(
            watchUploadDuration,
            [this, watchId]()
            {
                const auto position = watches_.find(watchId);
                if (position == watches_.end() || !position->second.entry.localPath)
                    return;
                auto& uploaded = position->second;
                const auto local = uploaded.entry.localPath->toUtf8();
                const auto entries = copyEntries(
                    world_->local, local, world_->remote, std::string{uploaded.entry.remotePath.value()}, world_->clock
                );
                std::uint64_t bytes = 0u;
                for (auto const& entry : entries)
                {
                    entry.apply();
                    bytes += entry.size;
                }
                uploaded.entry.uploading = false;
                uploaded.lastSync = SharedData::WatchSync{
                    .endedAt = static_cast<std::uint64_t>(world_->clock()),
                    .changes = entries.size(),
                    .bytes = bytes,
                };
                sendEntry(uploaded);
                sendProgress(uploaded);
            }
        );
    }

    void SimulatedSession::localFileChanged(std::string const& path)
    {
        std::vector<std::string> changed{};
        for (auto const& [watchId, watch] : watches_)
        {
            const auto isWatched = watch.entry.localPath && !watch.entry.stop && watch.entry.options.autoReupload &&
                (path + "/").starts_with(watch.entry.localPath->toUtf8() + "/");
            if (isWatched)
                changed.push_back(watchId);
        }
        for (auto const& watchId : changed)
            synchronizeWatch(watchId);
    }

    void SimulatedSession::trackDocument(std::string const& documentId, std::string const& path)
    {
        const auto remotePath = remotePathOf(path);
        if (!remotePath)
            return;
        const auto watchId = world_->newId();
        auto& watch = watches_[watchId];
        watch.entry = {
            .watchId = Ids::makeWatchId(watchId),
            .name = fileName(path),
            .remotePath = *remotePath,
            .options =
                {
                    .autoReupload = false,
                    .moveRemoteOnLocalMove = false,
                    .deleteRemoteOnLocalDelete = false,
                },
            .documentId = Ids::makeDocumentId(documentId),
        };
        sendEntry(watch);
    }

    void SimulatedSession::endDocument(std::string const& documentId)
    {
        for (auto watch = watches_.begin(); watch != watches_.end(); ++watch)
        {
            auto const& tracked = watch->second.entry.documentId;
            if (!tracked || tracked->value() != documentId)
                continue;
            world_->emit(fmt::format("FileTracker::{}::onEntryRemoved", id_), watch->first);
            watches_.erase(watch);
            return;
        }
    }

    void SimulatedSession::saveDocument(
        std::string const& documentId,
        std::string const& path,
        std::string content,
        std::function<void()> onSaved
    )
    {
        const auto setUploading = [this, documentId](bool isUploading)
        {
            for (auto& [watchId, watch] : watches_)
            {
                if (!watch.entry.documentId || watch.entry.documentId->value() != documentId)
                    continue;
                watch.entry.uploading = isUploading;
                sendEntry(watch);
            }
        };
        setUploading(true);
        const auto size = content.size();
        queue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(world_->newId()),
                    .type = OperationType::Upload,
                    .mode = OperationMode::PriorityQueued,
                    .totalBytes = size,
                    .remotePath = remotePathOf(path),
                    .allowOverwrite = true,
                    .queuedFirst = true,
                },
            .entries = {{
                .shownPath = path,
                .size = size,
                .apply =
                    [this, path, saved = std::move(content)]()
                {
                    world_->remote.write(path, saved, world_->clock());
                },
            }},
            .progressKind = ProgressKind::Single,
            .progressEvent = "onUploadProgress",
            .bytesPerSecond = uploadRate,
            .onEnd =
                [setUploading, saved = std::move(onSaved)](bool)
            {
                setUploading(false);
                saved();
            },
            .onProgress =
                [this, documentId](std::uint64_t sent, std::uint64_t total)
            {
                world_->emit(
                    "DocumentStore::onSaveProgress",
                    {{"documentId", documentId}, {"bytesSent", sent}, {"bytesTotal", total}}
                );
            },
        });
    }
}
