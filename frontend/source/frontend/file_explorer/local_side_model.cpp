#include <frontend/file_explorer/local_side_model.hpp>
#include <frontend/file_explorer/open_local_file.hpp>
#include <frontend/file_explorer/remote_side_model.hpp>
#include <frontend/file_explorer/file_explorer_texts.hpp>
#include <frontend/file_explorer/place_names.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/session_components/remote_operation_queue.hpp>
#include <frontend/session_components/file_tracking.hpp>
#include <frontend/session_components/document_tabs.hpp>
#include <nui-file-explorer/preprocessor.hpp>
#include <script-nui-components/popup_menu.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>

#include <ui5-sap-icons/icons/database.hpp>
#include <ui5-sap-icons/icons/download.hpp>
#include <ui5-sap-icons/icons/move.hpp>
#include <ui5-sap-icons/icons/upload.hpp>
#include <ui5-sap-icons/icons/open-folder.hpp>
#include <ui5-sap-icons/icons/document-text.hpp>
#include <ui5-sap-icons/icons/open-command-field.hpp>
#include <ui5-sap-icons/icons/detail-view.hpp>
#include <ui5-sap-icons/icons/show.hpp>

#include <nui/frontend/api/console.hpp>
#include <nui/frontend/utility/val_conversion.hpp>
#include <nui/rpc.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>
#include <gimo_ext/std-optional.hpp>

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace std::string_literals;

LocalSideModel::LocalSideModel(
    Persistence::UiOptions uiOptions,
    ConfirmDialog* confirmDialog,
    InputDialog* inputDialog,
    FilePropertyDialog* filePropertyDialog,
    ArchiveTransferDialog* archiveTransferDialog,
    LocalSideModel const* firstSide
)
    : SideModel{
          std::move(uiOptions), confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog
      }
    , pathSuggestionCache_{
          [](
              std::filesystem::path const& dirPath,
              std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
          )
          {
              Nui::val args = Nui::val::object();
              args.set("path", dirPath.generic_string());

              Nui::RpcClient::callWithBackChannel(
                  "RpcFilesystem::listFiles",
                  [dirPath, onResultsAvailable = std::move(onResultsAvailable)](Nui::val val)
                  {
                      if (!val.hasOwnProperty("success"))
                      {
                          Log::error("Invalid response from RpcFilesystem::listFiles");
                          Nui::WebApi::Console::error(val);
                          onResultsAvailable({});
                          return;
                      }

                      const auto success = val["success"].as<bool>();
                      if (!success)
                      {
                          const auto error = language->translate(val["error"].as<std::string>());
                          Log::error("Failed to list files: {}", error);
                          onResultsAvailable({});
                          return;
                      }

                      std::vector<std::filesystem::path> listing{};
                      const auto files = val["files"];
                      for (const auto& file : files)
                      {
                          // Dirs only
                          if (static_cast<std::filesystem::file_type>(file["type"].as<int>()) ==
                              std::filesystem::file_type::directory)
                          {
                              listing.emplace_back(dirPath / file["name"].as<std::string>());
                          }
                      }

                      onResultsAvailable(listing);
                  },
                  args
              );
          },
          0.,
      }
{
    if (firstSide)
        favorites_ = firstSide->favorites_;
    else
        setFavorites(uiOptions_.localFavorites);
    probeOpenerCapabilities();
}

void LocalSideModel::probeOpenerCapabilities()
{
    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::openerCapabilities",
        lifetime_.guarded(
            [this](Nui::val val)
            {
                if (!val.hasOwnProperty("success") || !val["success"].as<bool>())
                {
                    Log::warn("RpcFilesystem::openerCapabilities failed or unavailable; assuming capable.");
                    return;
                }

                SharedData::OpenerCapabilities caps{};
                try
                {
                    Nui::convertFromVal(val["capabilities"], caps);
                }
                catch (std::exception const& e)
                {
                    Log::warn("Failed to parse openerCapabilities response: {}", e.what());
                    return;
                }

                openerCaps_ = caps;
                Log::info(
                    "Opener capabilities: canOpenFile={}, canOpenInFileManager={}, reason='{}'",
                    caps.canOpenFile,
                    caps.canOpenInFileManager,
                    caps.reason
                );

                if (!caps.canOpenFile || !caps.canOpenInFileManager)
                {
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                        .headerText = language->get("localSideModel", "portalUnavailableHeader"),
                        .text = fmt::format(
                            fmt::runtime(language->get("localSideModel", "portalUnavailableText")),
                            language->translate(caps.reason)
                        ),
                        .buttons = ConfirmDialog::Button::Ok,
                        .neverShowAgainId = "localSideModel.portalUnavailable",
                    });
                }
            }
        )
    );
}

// --- IPlacesProvider ---

namespace
{
    struct LocalPlace
    {
        std::string kind;
        std::string name;
        std::string path;
    };

    /**
     * @brief The local default places, asked from the backend once and shared by every session.
     */
    std::optional<std::vector<LocalPlace>> localPlacesCache{};

    /**
     * @brief Requests waiting for the one backend call in flight.
     */
    std::vector<std::function<void(std::vector<LocalPlace> const&)>> pendingLocalPlacesRequests{};

    std::vector<LocalSideModel::PlaceEntry> toPlaceEntries(std::vector<LocalPlace> const& places)
    {
        std::vector<LocalSideModel::PlaceEntry> entries;
        entries.reserve(places.size());
        std::ranges::transform(
            places,
            std::back_inserter(entries),
            [](LocalPlace const& place)
            {
                return LocalSideModel::PlaceEntry{
                    .icon = iconForPlaceKind(place.kind),
                    .name = placeDisplayName(place.kind, place.name),
                    .path = place.path,
                };
            }
        );
        return entries;
    }

    void finishLocalPlacesRequests(std::vector<LocalPlace> const& places)
    {
        for (auto const& pending : std::exchange(pendingLocalPlacesRequests, {}))
            pending(places);
    }
}

void LocalSideModel::requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback)
{
    if (localPlacesCache)
        return callback(toPlaceEntries(*localPlacesCache));

    pendingLocalPlacesRequests.push_back(
        [callback = std::move(callback)](std::vector<LocalPlace> const& places)
        {
            callback(toPlaceEntries(places));
        }
    );
    if (pendingLocalPlacesRequests.size() > 1)
        return;

    Nui::RpcClient::callWithBackChannel(
        "NuiFileExplorer::DefaultPlaces::list",
        [](Nui::val val)
        {
            if (!val.hasOwnProperty("success") || !val["success"].as<bool>())
            {
                Log::error("DefaultPlaces::list failed");
                finishLocalPlacesRequests({});
                return;
            }

            std::vector<LocalPlace> places;
            const auto list = val["places"];
            const auto length = list["length"].as<int>();
            places.reserve(length);
            for (int index = 0; index < length; ++index)
            {
                places.push_back({
                    .kind = list[index]["kind"].as<std::string>(),
                    .name = list[index]["name"].as<std::string>(),
                    .path = list[index]["path"].as<std::string>(),
                });
            }
            localPlacesCache = places;
            finishLocalPlacesRequests(places);
        }
    );
}

bool LocalSideModel::showRootEntry() const
{
    return STRINGIZE_EXPANDED(BROWSER_ENGINE) != "webview2"s;
}

// --- IDrivesProvider ---

NuiFileExplorer::IDrivesProvider* LocalSideModel::drivesProvider()
{
    if (STRINGIZE_EXPANDED(BROWSER_ENGINE) == "webview2"s)
        return this;
    else
        return nullptr;
}

void LocalSideModel::requestDrives(std::function<void(std::vector<PlaceEntry>)> callback)
{
    if (STRINGIZE_EXPANDED(BROWSER_ENGINE) == "webview2"s)
    {
        Nui::RpcClient::callWithBackChannel(
            "NuiFileExplorer::Drives::list",
            [callback = std::move(callback)](Nui::val val)
            {
                if (!val.hasOwnProperty("success") || !val["success"].as<bool>())
                {
                    Log::error("Drives::list failed");
                    callback({});
                    return;
                }
                std::vector<PlaceEntry> entries;
                const auto drives = val["drives"];
                const auto length = drives["length"].as<int>();
                entries.reserve(static_cast<std::size_t>(length));
                for (int index = 0; index < length; ++index)
                {
                    entries.push_back({
                        .icon = Ui5Icons::database(),
                        .name = drives[index]["name"].as<std::string>(),
                        .path = drives[index]["path"].as<std::string>(),
                    });
                }
                callback(std::move(entries));
            }
        );
        return;
    }

    callback({});
}

void LocalSideModel::onActivateItem(NuiFileExplorer::Item const& item)
{
    if (!item.isDirectoryLike())
    {
        auto openExternally = [this, item]()
        {
            if (openerCaps_.canOpenFile)
                onOpen(item, false);
        };
        if (documentTabs_ != nullptr && documentTabs_->doubleClickTriesEditor(item))
            return openInEditor(item, EditorOpening::DoubleClick, lifetime_.guarded(std::move(openExternally)));
        return openExternally();
    }

    Log::debug("Local onActivateItem: {}.", item.displayName());
    navigateInto(item);
}
void LocalSideModel::onNewItem(NuiFileExplorer::Item::Type type)
{
    promptNewItem<Paths::LocalPath>(
        type,
        [this, type](Paths::LocalPath const& path)
        {
            if (type == NuiFileExplorer::Item::Type::Directory)
                return createItem(
                    "RpcFilesystem::createDirectory",
                    "path",
                    path,
                    language->get("localSideModel", "createDirectoryFailedTitle")
                );
            createItem(
                "RpcFilesystem::createFile", "filePath", path, language->get("localSideModel", "createFileFailedTitle")
            );
        }
    );
}

void LocalSideModel::createItem(
    char const* function,
    char const* pathArgument,
    Paths::LocalPath const& path,
    std::string failedTitle
)
{
    Nui::val args = Nui::val::object();
    args.set(pathArgument, path.toUtf8());

    Nui::RpcClient::callWithBackChannel(
        function,
        lifetime_.guarded(
            [this, function, failedTitle = std::move(failedTitle)](Nui::val val)
            {
                const auto error = [&val]() -> std::optional<std::string>
                {
                    if (!val.hasOwnProperty("success"))
                        return language->get("localSideModel", "invalidResponseFromBackend");
                    if (val["success"].as<bool>())
                        return std::nullopt;
                    return language->translate(val["error"].as<std::string>());
                }();
                if (!error)
                {
                    announceFilesChanged();
                    return navigateTo(currentPath_.value());
                }

                Log::error("{} failed: {}", function, *error);
                confirmDialog_->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = failedTitle,
                    .text = *error,
                    .buttons = ConfirmDialog::Button::Ok,
                });
            }
        ),
        args
    );
}

void LocalSideModel::onDelete(std::vector<NuiFileExplorer::Item> const& items)
{
    if (items.empty())
        return;

    const bool anyDirectory = std::ranges::any_of(
        items,
        [](NuiFileExplorer::Item const& item)
        {
            return item.type == NuiFileExplorer::Item::Type::Directory;
        }
    );
    // Local directories go with their content in one step, unlike remote ones there is no second question.
    const auto text = anyDirectory ? fmt::format(
                                         "{}\n{}",
                                         language->get("localSideModel", "deleteSelectedConfirm"),
                                         language->get("localSideModel", "deleteDirectoriesWithContent")
                                     )
                                   : language->get("localSideModel", "deleteSelectedConfirm");

    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("localSideModel", "deleteLocalItemsQuestion"),
        .text = text,
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
        .focusButton = ConfirmDialog::Button::No,
        .listItems = pathList(items),
        .askedBy = this,
        .onClose = lifetime_.guarded(
            [this, items, anyDirectory](std::optional<ConfirmDialog::Button> button)
            {
                if (!button || *button != ConfirmDialog::Button::Yes)
                {
                    Log::info("Delete items cancelled");
                    return;
                }

                std::vector<Paths::LocalPath> targets;
                targets.reserve(items.size());
                for (const auto& item : items)
                {
                    auto path = localPathOf(item);
                    if (!path)
                        return showPathRefused(language->get("localSideModel", "deleteFilesFailedTitle"), path.error());
                    targets.push_back(*std::move(path));
                }

                // Deleting a directory can take long, so it runs in the local operation queue with a card of its own.
                if (!anyDirectory)
                    return deleteFilesDirectly(targets);
                if (!operationQueue_)
                {
                    Log::warn("Cannot queue the delete of local items: no operation queue is set");
                    return showDeleteFailed(language->get("operationQueue", "unknownError"));
                }
                operationQueue_->enqueueLocalDelete(
                    targets,
                    lifetime_.guarded(
                        [this, targets](std::optional<std::string> const& error)
                        {
                            if (!error)
                            {
                                std::vector<std::string> texts;
                                texts.reserve(targets.size());
                                std::ranges::transform(
                                    targets,
                                    std::back_inserter(texts),
                                    [](Paths::LocalPath const& target)
                                    {
                                        return target.toUtf8();
                                    }
                                );
                                return markPendingDelete(texts);
                            }
                            const auto reason = language->translate(*error);
                            Log::error("Failed to queue the delete of local items: {}", reason);
                            showDeleteFailed(reason);
                        }
                    )
                );
            }
        ),
    });
}

void LocalSideModel::deleteFilesDirectly(std::vector<Paths::LocalPath> const& targets)
{
    Nui::val args = Nui::val::object();
    args.set("paths", Nui::val::array());
    for (auto const& target : targets)
        args["paths"].call<void>("push", target.toUtf8());

    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::removeSome",
        lifetime_.guarded(
            [this](Nui::val val)
            {
                const auto error = [&val]() -> std::optional<std::string>
                {
                    if (!val.hasOwnProperty("success"))
                        return language->get("localSideModel", "invalidResponseFromBackend");
                    if (val["success"].as<bool>())
                        return std::nullopt;
                    return language->translate(val["error"].as<std::string>());
                }();
                if (error)
                {
                    Log::error("Failed to delete local items: {}", *error);
                    showDeleteFailed(*error);
                }
                else
                    Log::info("Local items deleted");
                // The listing shows what is gone, also after a failure that kept some items.
                announceFilesChanged();
                navigateTo(currentPath_.value());
            }
        ),
        args
    );
}

void LocalSideModel::showDeleteFailed(std::string const& reason)
{
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("localSideModel", "deleteFilesFailedTitle"),
        .text = reason,
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void LocalSideModel::onTransfer(
    NuiFileExplorer::ISideModel& target,
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir
)
{
    if (!canUpload())
        return;

    if (items.empty())
        return;
    auto const* const remote = dynamic_cast<RemoteSideModel*>(&target);
    if (!remote)
        return Log::error("Only a remote side takes uploads.");
    const auto directory = remote->currentRemotePath().and_then(
        [&subDir](Paths::RemotePath const& listed)
        {
            return FileExplorer::targetDirectoryOf(listed, subDir);
        }
    );
    if (!directory)
        return showPathRefused(language->get("localSideModel", "transferFailedTitle"), directory.error());
    uploadInto(items, *directory, {});
}

void LocalSideModel::uploadInto(
    std::vector<NuiFileExplorer::Item> const& items,
    Paths::RemotePath const& directory,
    TargetCheck mayTransfer
)
{
    if (!canUpload())
        return;

    Log::info("Upload items requested: {}", items.size());
    confirmUploads(
        items,
        directory,
        [this](NuiFileExplorer::Item const& item)
        {
            return localPathOf(item);
        },
        std::move(mayTransfer),
        lifetime_.guarded(
            [this](std::vector<SharedData::BulkUploadEntry> accepted)
            {
                enqueueUploads(std::move(accepted));
            }
        )
    );
}

void LocalSideModel::onUploadAndWatch(
    NuiFileExplorer::Item const& item,
    Paths::RemotePath const& directory,
    TargetCheck mayTransfer
)
{
    if (!canUpload())
        return;

    if (fileTracking_ == nullptr)
    {
        Log::error("File tracking is not available, cannot upload and watch.");
        return;
    }
    const auto refusedTitle = language->get("localSideModel", "uploadAndWatchFailedTitle");
    const auto path = localPathOf(item);
    if (!path)
        return showPathRefused(refusedTitle, path.error());
    Log::info("Upload and watch requested: {} into {}", path->toUtf8(), directory.value());

    auto showRefused = lifetime_.guarded(
        [this, refusedTitle](std::string const& reason)
        {
            confirmDialog_->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                .headerText = refusedTitle,
                .text = reason,
                .buttons = ConfirmDialog::Button::Ok,
            });
        }
    );
    // The watch reports the item canonical, so it uploads under that name: a symbolic link under its target's.
    fileTracking_->checkUploadAndWatch(
        *path,
        directory,
        lifetime_.guarded(
            [this, item, directory, mayTransfer = std::move(mayTransfer), showRefused](
                Paths::LocalPath const& canonicalItem
            )
            {
                confirmUploads(
                    {item},
                    directory,
                    [canonicalItem](NuiFileExplorer::Item const&) -> std::expected<Paths::LocalPath, Paths::PathError>
                    {
                        return canonicalItem;
                    },
                    mayTransfer,
                    lifetime_.guarded(
                        [this, showRefused](std::vector<SharedData::BulkUploadEntry> accepted)
                        {
                            if (accepted.empty() || fileTracking_ == nullptr)
                                return;
                            fileTracking_->uploadAndWatch(
                                accepted.front().source, accepted.front().destination, showRefused
                            );
                        }
                    )
                );
            }
        ),
        showRefused
    );
}

void LocalSideModel::confirmUploads(
    std::vector<NuiFileExplorer::Item> const& items,
    Paths::RemotePath const& directory,
    std::function<std::expected<Paths::LocalPath, Paths::PathError>(NuiFileExplorer::Item const&)> const& sourceOf,
    TargetCheck mayTransfer,
    std::function<void(std::vector<SharedData::BulkUploadEntry>)> onAccepted
)
{
    auto candidates = transferCandidates<SharedData::BulkUploadEntry>(items, sourceOf, directory);
    if (!candidates)
        return showPathRefused(language->get("localSideModel", "transferFailedTitle"), candidates.error());

    confirmTransfer<SharedData::BulkUploadEntry>(
        *std::move(candidates),
        {
            .headerText = language->get("localSideModel", "uploadConfirmTitle"),
            .singleText = language->get("localSideModel", "uploadSingleConfirmText"),
            .multipleText = language->get("localSideModel", "uploadMultipleConfirmText"),
            .destinationDirectory = directory.value(),
            .overwriteHeaderText = language->get("localSideModel", "fileAlreadyExistsOverwriteHeader"),
            .overwriteText = language->get("localSideModel", "fileAlreadyExistsOverwrite"),
        },
        std::move(mayTransfer),
        std::move(onAccepted)
    );
}

void LocalSideModel::onDropExternal(
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir,
    NuiFileExplorer::DropAction suggested,
    bool /*mayBeIncomplete*/
)
{
    // No warning here, the question to move or copy lists the items that arrived.
    onDropOnSide(items, subDir, suggested);
}

std::expected<std::vector<SharedData::LocalCopyEntry>, Paths::PathError> LocalSideModel::localCopyCandidates(
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir
) const
{
    return currentLocalPath() >>=
        gimo::and_then(
            [&subDir](Paths::LocalPath const& directory)
            {
                return FileExplorer::targetDirectoryOf(directory, subDir);
            }
        ) |
        gimo::and_then(
            [this, &items](Paths::LocalPath const& directory)
            {
                return transferCandidates<SharedData::LocalCopyEntry>(
                    items,
                    [this](NuiFileExplorer::Item const& item)
                    {
                        return localPathOf(item);
                    },
                    directory
                );
            }
        );
}

bool LocalSideModel::areInPlace(std::vector<SharedData::LocalCopyEntry> const& candidates)
{
    return std::ranges::all_of(
        candidates,
        [](SharedData::LocalCopyEntry const& candidate)
        {
            return candidate.source == candidate.destination;
        }
    );
}

std::vector<SharedData::LocalCopyEntry>::const_iterator
LocalSideModel::findIntoItself(std::vector<SharedData::LocalCopyEntry> const& candidates)
{
    return std::ranges::find_if(
        candidates,
        [](SharedData::LocalCopyEntry const& candidate)
        {
            return candidate.isDirectory && candidate.source != candidate.destination &&
                candidate.destination.isWithin(candidate.source);
        }
    );
}

std::optional<NuiFileExplorer::DropHint>
LocalSideModel::dropHint(NuiFileExplorer::DraggedItems const& dragged) const
{
    using Origin = NuiFileExplorer::DraggedItems::Origin;

    if (dragged.origin == Origin::NoItem)
        return refusedDropHint();
    const auto directory = currentLocalPath().and_then(
        [&dragged](Paths::LocalPath const& listed)
        {
            return FileExplorer::targetDirectoryOf(listed, dragged.subDir);
        }
    );
    if (!directory)
        return std::nullopt;
    if (dragged.origin == Origin::OtherKind)
    {
        return dropHintTo(
            Ui5Icons::download(), language->get("fileExplorer", "contextMenu", "downloadTarget"), directory->toUtf8()
        );
    }
    if (dragged.origin == Origin::SameKind)
    {
        // See onDropOnSide() and copyOrMove().
        const auto candidates = localCopyCandidates(dragged.items, dragged.subDir);
        if (!candidates || findIntoItself(*candidates) != candidates->end())
            return refusedDropHint();
        if (dragged.suggested == NuiFileExplorer::DropAction::Move && areInPlace(*candidates))
            return std::nullopt;
    }
    return dropHintTo(Ui5Icons::move(), language->get("fileExplorer", "moveOrCopyTarget"), directory->toUtf8());
}

void LocalSideModel::onDropOnSide(
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir,
    NuiFileExplorer::DropAction suggested
)
{
    using NuiFileExplorer::DropAction;

    auto candidates = localCopyCandidates(items, subDir);
    if (!candidates)
        return showPathRefused(language->get("localSideModel", "copyFailedTitle"), candidates.error());
    if (candidates->empty())
        return;
    // Items let go where they already are were most likely dropped by accident, a move would not change anything.
    const auto inPlace = areInPlace(*candidates);
    if (inPlace && suggested == DropAction::Move)
        return;

    const auto destinationDirectory = candidates->front().destination.parent().value_or(Paths::LocalPath{});
    const auto text = candidates->size() > 1
        ? fmt::format(
              fmt::runtime(language->get("localSideModel", "dropMultipleConfirmText")),
              candidates->size(),
              destinationDirectory.toUtf8()
          )
        : fmt::format(
              fmt::runtime(language->get("localSideModel", "dropSingleConfirmText")),
              candidates->front().destination.filename()->view(),
              destinationDirectory.toUtf8()
          );
    auto buttonLabels = localizedButtonLabels();
    buttonLabels.yes = language->get("localSideModel", "moveButton");
    buttonLabels.no = language->get("localSideModel", "copyButton");

    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
        .headerText = language->get("localSideModel", "dropConfirmTitle"),
        .text = text,
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::Cancel,
        .focusButton = suggested == DropAction::Copy ? ConfirmDialog::Button::No : ConfirmDialog::Button::Yes,
        .buttonLabels = std::move(buttonLabels),
        .listItems = pathList(items),
        .askedBy = this,
        .onClose = lifetime_.guarded(
            [this, candidates = *std::move(candidates)](std::optional<ConfirmDialog::Button> button) mutable
            {
                if (button == ConfirmDialog::Button::Yes)
                    return copyOrMove(std::move(candidates), DropAction::Move);
                if (button == ConfirmDialog::Button::No)
                    return copyOrMove(std::move(candidates), DropAction::Copy);
                Log::info("Local drop cancelled");
            }
        ),
    });
}

void LocalSideModel::onPasteOnSide(
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir,
    NuiFileExplorer::DropAction action,
    std::function<void()> onQueued
)
{
    auto candidates = localCopyCandidates(items, subDir);
    if (!candidates)
        return showPathRefused(language->get("localSideModel", "copyFailedTitle"), candidates.error());
    copyOrMove(*std::move(candidates), action, std::move(onQueued));
}

void LocalSideModel::copyOrMove(
    std::vector<SharedData::LocalCopyEntry> candidates,
    NuiFileExplorer::DropAction action,
    std::function<void()> onQueued
)
{
    using NuiFileExplorer::DropAction;

    const auto intoItself = findIntoItself(candidates);
    if (intoItself != candidates.end())
        return showCopyFailed(
            fmt::format(
                fmt::runtime(language->get("localSideModel", "copyIntoItself")), intoItself->source.toUtf8()
            )
        );

    // A copy onto its own source is put next to it under a free name, nothing can be replaced.
    std::vector<SharedData::LocalCopyEntry> duplicates;
    std::vector<SharedData::LocalCopyEntry> checked;
    for (auto& candidate : candidates)
    {
        if (candidate.source != candidate.destination)
            checked.push_back(std::move(candidate));
        else if (action == DropAction::Copy)
            duplicates.push_back(std::move(candidate));
    }

    auto enqueue = lifetime_.guarded(
        [this, duplicates = std::move(duplicates), action, onQueued = std::move(onQueued)](
            std::vector<SharedData::LocalCopyEntry> accepted
        )
        {
            accepted.insert(accepted.end(), duplicates.begin(), duplicates.end());
            if (accepted.empty())
                return;
            if (!operationQueue_)
            {
                Log::warn("Cannot queue the copy of local items: no operation queue is set");
                return showCopyFailed(language->get("operationQueue", "unknownError"));
            }
            operationQueue_->enqueueLocalCopy(
                {.entries = std::move(accepted), .move = action == DropAction::Move},
                lifetime_.guarded(
                    [this, onQueued](std::optional<std::string> const& error)
                    {
                        if (!error)
                        {
                            if (onQueued)
                                onQueued();
                            return;
                        }
                        const auto reason = language->translate(*error);
                        Log::error("Failed to queue the copy of local items: {}", reason);
                        showCopyFailed(reason);
                    }
                )
            );
        }
    );
    if (checked.empty())
        return enqueue({});
    checkDestinations<SharedData::LocalCopyEntry>(
        std::move(checked),
        {
            .overwriteHeaderText = language->get("localSideModel", "copyOverwriteHeader"),
            .overwriteText = language->get("localSideModel", "copyOverwriteText"),
        },
        {},
        std::move(enqueue)
    );
}

void LocalSideModel::showCopyFailed(std::string const& reason)
{
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("localSideModel", "copyFailedTitle"),
        .text = reason,
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void LocalSideModel::onRename(NuiFileExplorer::Item const& item)
{
    Log::info("Rename item requested: {}", item.name);
    // The item's own path: the explorer may already show another directory.
    promptRename(item, localPathOf(item));
}

namespace
{
    std::optional<Nui::val> presentField(Nui::val const& source, char const* key)
    {
        if (!source.hasOwnProperty(key))
            return std::nullopt;
        auto value = source[key];
        if (value.isNull() || value.isUndefined())
            return std::nullopt;
        return value;
    }

    template <typename ValueT>
    ValueT fieldOrDefault(Nui::val const& source, char const* key)
    {
        return presentField(source, key) >>=
            gimo::and_map(
                [](Nui::val const& value)
                {
                    return value.as<ValueT>();
                }
            ) |
            gimo::value_or(ValueT{});
    }

    /**
     * @brief The entry the backend describes in @p source, with the entry a symlink resolves to when @p source
     *        carries it.
     */
    SharedData::DirectoryEntry directoryEntryOf(Nui::val const& source)
    {
        SharedData::DirectoryEntry entry{
            .name = source["name"].as<std::string>(),
            .type = SharedData::fileTypeFromStdFilesystemType(
                static_cast<std::filesystem::file_type>(source["type"].as<int>())
            ),
            .size = fieldOrDefault<std::uint64_t>(source, "size"),
            .uid = fieldOrDefault<std::uint32_t>(source, "uid"),
            .gid = fieldOrDefault<std::uint32_t>(source, "gid"),
            .owner = fieldOrDefault<std::string>(source, "owner"),
            .group = fieldOrDefault<std::string>(source, "group"),
            .permissions = static_cast<std::filesystem::perms>(fieldOrDefault<std::uint32_t>(source, "permissions")),
            .atime = fieldOrDefault<std::uint64_t>(source, "atime"),
            .atimeNsec = fieldOrDefault<std::uint32_t>(source, "atimeNsec"),
            .createTime = fieldOrDefault<std::uint64_t>(source, "createTime"),
            .createTimeNsec = fieldOrDefault<std::uint32_t>(source, "createTimeNsec"),
            .mtime = fieldOrDefault<std::uint64_t>(source, "mtime"),
            .mtimeNsec = fieldOrDefault<std::uint32_t>(source, "mtimeNsec"),
            .acl = fieldOrDefault<std::string>(source, "acl"),
        };
        if (const auto valid = presentField(source, "nameIsValidUtf8"); valid)
            entry.nameIsValidUtf8 = valid->as<bool>();
        if (const auto link = presentField(source, "linkTarget"); link)
            entry.linkTarget = link->as<std::string>();
        if (const auto target = presentField(source, "resolvedTarget"); target && entry.isSymlink())
            entry.resolvedTarget = std::make_shared<SharedData::DirectoryEntry>(directoryEntryOf(*target));
        return entry;
    }
}

void LocalSideModel::onProperties(NuiFileExplorer::Item const& item)
{
    // The listing carries fewer fields than the dialog shows, the full entry is asked for here.
    auto fallback = static_cast<SharedData::DirectoryEntry>(item);
    const auto path = localPathOf(item);
    if (!path)
    {
        Log::warn("Properties of '{}' use the listed entry: {}", item.name, path.error().toString());
        filePropertyDialog_->open(fallback, std::string{item.displayName()});
        return;
    }
    Nui::val args = Nui::val::object();
    args.set("path", path->toUtf8());

    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::properties",
        lifetime_.guarded(
            [this, fallback = std::move(fallback), displayPath = path->toUtf8()](Nui::val val) mutable
            {
                const auto useFallback = [this, &fallback, &displayPath]()
                {
                    filePropertyDialog_->open(fallback, displayPath);
                };

                if (!val.hasOwnProperty("success") || !val["success"].as<bool>())
                {
                    Log::warn("RpcFilesystem::properties failed; opening dialog with cached entry");
                    useFallback();
                    return;
                }
                if (!val.hasOwnProperty("entry") || val["entry"].isNull() || val["entry"].isUndefined())
                {
                    useFallback();
                    return;
                }

                const auto full = directoryEntryOf(val["entry"]);

                std::string resolvedPath{};
                if (val.hasOwnProperty("resolvedPath") && val["resolvedPath"].isString())
                    resolvedPath = val["resolvedPath"].as<std::string>();
                filePropertyDialog_->open(full, displayPath, std::move(resolvedPath));
            }
        ),
        args
    );
}
void LocalSideModel::onError(NuiFileExplorer::Error const& fileExplorerError)
{
    const auto error = fileExplorerErrorText(fileExplorerError);
    Log::error("File grid error (local side): {}", error);
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("localSideModel", "fileGridError"),
        .text = error,
        .buttons = ConfirmDialog::Button::Ok,
    });
}

std::optional<std::filesystem::path> LocalSideModel::parentOf(std::filesystem::path const& directory) const
{
    return FileExplorer::parentOf<Paths::LocalPath>(directory.generic_string());
}

void LocalSideModel::onOutdated()
{
    reapplySelectionOnce_ = true;
    // A directory the user is just opening is not left, its error is for them to see.
    const auto whenGone = currentPath_.value() == listedPath_ ? WhenGone::ShowParent : WhenGone::ShowError;
    listDirectory(currentPath_.value(), whenGone);
}

void LocalSideModel::openRestoredDirectory(std::filesystem::path const& directory)
{
    listDirectory(directory, WhenGone::ShowParent);
}

void LocalSideModel::navigateTo(std::filesystem::path const& path)
{
    listDirectory(path, WhenGone::ShowError);
}

void LocalSideModel::listDirectory(std::filesystem::path const& path, WhenGone whenGone)
{
    const auto target = FileExplorer::navigationTarget<Paths::LocalPath>(path.generic_string());
    Log::info("Local navigating to: {}", target);
    preNavigatePath_ = currentPath_.value();
    enter(target);

    Nui::val args = Nui::val::object();
    args.set("path", currentPath_.value().generic_string());

    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::listFiles",
        lifetime_.guarded(
            [this, whenGone, directory = currentPath_.value()](Nui::val val)
            {
                if (!val.hasOwnProperty("success"))
                    return onDirectoryListing(
                        directory, std::nullopt, language->get("localSideModel", "invalidResponseFromBackend")
                    );
                const bool leaves = whenGone == WhenGone::ShowParent && val.hasOwnProperty("isGone") &&
                    val["isGone"].as<bool>() && directory == currentPath_.value();
                if (const auto parent = leaves ? parentOf(directory) : std::nullopt)
                {
                    unopenedPath_ = directory;
                    return listDirectory(*parent, whenGone);
                }
                if (!val["success"].as<bool>())
                    return onDirectoryListing(
                        directory, std::nullopt, language->translate(val["error"].as<std::string>())
                    );

                std::vector<SharedData::DirectoryEntry> directoryEntries;
                const auto files = val["files"];
                const auto fileCount = files["length"].as<int>();
                directoryEntries.reserve(static_cast<std::size_t>(fileCount));
                for (int index = 0; index < fileCount; ++index)
                    directoryEntries.push_back(directoryEntryOf(files[index]));

                onDirectoryListing(directory, std::move(directoryEntries));
            }
        ),
        args
    );
}

void LocalSideModel::enqueueUploads(std::vector<SharedData::BulkUploadEntry> accepted)
{
    // One file shows as a single transfer card with progress and resume, directories need the scan of a bulk.
    if (accepted.size() == 1 && !accepted.front().isDirectory)
        return enqueueSingleUpload(accepted.front(), accepted.front().mayOverwrite, true);
    uploadQueue_->enqueueBulkUpload(
        std::move(accepted),
        /*allowOverwrite*/ false,
        /*insertRefresh*/ true,
        SharedData::OperationMode::Queued,
        /*onEachComplete*/ {},
        lifetime_.guarded(
            [this](bool success, std::string const& info)
            {
                if (success)
                    return;
                Log::error("Bulk upload failed: {}", info);
                confirmDialog_->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("localSideModel", "uploadFailed"),
                    .text = info,
                    .buttons = ConfirmDialog::Button::Ok,
                });
            }
        )
    );
}

void LocalSideModel::enqueueSingleUpload(
    SharedData::BulkUploadEntry const& entry,
    bool allowOverwrite,
    bool insertRefresh
)
{
    uploadQueue_->enqueueUpload(
        entry.source,
        entry.destination,
        entry.sizeBytes,
        lifetime_.guarded(
            [this, source = entry.source](std::optional<Ids::OperationId> const& opId, std::string const& info)
            {
                if (!opId)
                {
                    Log::error("Failed to create upload operation: {}", info);
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = "",
                        .text = fmt::format(
                            fmt::runtime(language->get("localSideModel", "failedToEnqueueUpload")),
                            source.toUtf8(),
                            info
                        ),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                    return;
                }
                Log::info("Upload operation created with id: {}", opId->value());
            }
        ),
        allowOverwrite,
        insertRefresh
    );
}

std::vector<NuiFileExplorer::ContextMenuItem> LocalSideModel::refusedUploadMenuItems() const
{
    namespace Snc = ScriptNuiComponents;

    const auto refused = [this](char const* key, Nui::ElementRenderer icon)
    {
        return Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", key),
            std::move(icon),
            {},
            /*disabled=*/true,
            /*shortcut=*/{},
            transferRefusal()
        );
    };
    return {
        refused("upload", Ui5Icons::upload()),
        refused("uploadAsArchive", Ui5Icons::upload()),
        refused("uploadAndWatch", Ui5Icons::show()),
        Snc::PopupMenu::separator(),
    };
}

std::vector<NuiFileExplorer::ContextMenuItem> LocalSideModel::uploadMenuItems(
    std::vector<NuiFileExplorer::Item> const& selectedItems,
    NuiFileExplorer::OtherSide const& remote
)
{
    namespace Snc = ScriptNuiComponents;

    auto* const target = dynamic_cast<RemoteSideModel*>(remote.model);
    if (!target)
        return remote.kind == sideKindOf(SideOrigin::Remote) ? refusedUploadMenuItems()
                                                             : std::vector<NuiFileExplorer::ContextMenuItem>{};
    const auto directory = target->enteredRemotePath();
    const bool canUpload = !selectedItems.empty() && directory;
    const auto refusedHint =
        directory ? std::string{} : language->get("fileExplorer", "contextMenu", "noTransferTargetHint");
    // A single directory selected on the remote side receives a watched upload, any other selection is ignored.
    auto const* const selectedDirectory = onlyDirectoryOf(remote.selectedItems);
    const auto watchDirectory = selectedDirectory
        ? target->currentRemotePath().and_then(
              [selectedDirectory](Paths::RemotePath const& listed)
              {
                  return FileExplorer::targetDirectoryOf(listed, selectedDirectory->name);
              }
          )
        : directory;
    const bool watchesEntered = directory && watchDirectory && *watchDirectory == *directory;
    const auto watchHint = [&]()
    {
        if (selectedDirectory)
            return "uploadAndWatchIntoSelectionHint";
        return remote.isShown ? "uploadAndWatchHint" : "uploadAndWatchHiddenHint";
    }();

    std::vector<NuiFileExplorer::ContextMenuItem> items;
    if (!remote.isShown && directory)
        items.push_back(transferTargetMenuItem("uploadTarget", directory->value()));
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "upload"),
            Ui5Icons::upload(),
            [this,
                selectedItems,
                directory,
                mayTransfer =
                    checkOfEnteredDirectory(*target, language->get("localSideModel", "transferFailedTitle"))]()
            {
                uploadInto(selectedItems, *directory, mayTransfer);
            },
            !canUpload,
            /*shortcut=*/{},
            refusedHint
        )
    );
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "uploadAsArchive"),
            Ui5Icons::upload(),
            [this,
                selectedItems,
                directory,
                mayTransfer =
                    checkOfEnteredDirectory(*target, language->get("localSideModel", "archiveUploadFailed"))]()
            {
                onTransferAsArchive(*directory, selectedItems, mayTransfer);
            },
            !canUpload || archiveTransferDialog_ == nullptr,
            /*shortcut=*/{},
            refusedHint
        )
    );
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "uploadAndWatch"),
            Ui5Icons::show(),
            [this,
                selectedItems,
                watchDirectory,
                mayTransfer = watchesEntered
                    ? checkOfEnteredDirectory(*target, language->get("localSideModel", "uploadAndWatchFailedTitle"))
                    : TargetCheck{}]()
            {
                onUploadAndWatch(selectedItems.front(), *watchDirectory, mayTransfer);
            },
            selectedItems.size() != 1 || !watchDirectory || fileTracking_ == nullptr,
            /*shortcut=*/{},
            watchDirectory
                ? fmt::format(
                      fmt::runtime(language->get("fileExplorer", "contextMenu", watchHint)), watchDirectory->value()
                  )
                : refusedHint
        )
    );
    items.push_back(Snc::PopupMenu::separator());
    return items;
}

std::vector<NuiFileExplorer::ContextMenuItem> LocalSideModel::contextMenuItems(
    std::vector<NuiFileExplorer::Item> const& selectedItems,
    std::optional<NuiFileExplorer::OtherSide> const& otherSide
)
{
    namespace Snc = ScriptNuiComponents;
    const bool singleItem = selectedItems.size() == 1;

    auto items = renameAndDeleteMenuItems(selectedItems);
    if (otherSide)
    {
        std::ranges::copy(otherSide->transferMenuItems, std::back_inserter(items));
        std::ranges::move(uploadMenuItems(selectedItems, *otherSide), std::back_inserter(items));
    }

    const auto singleFile =
        singleItem && !selectedItems.front().isParentLink && !selectedItems.front().isDirectoryLike();
    const auto remainingItems = std::vector<NuiFileExplorer::ContextMenuItem>{
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openInEditor"),
            Ui5Icons::document_text(),
            [this, selectedItems]()
            {
                onOpenInEditor(selectedItems.front());
            },
            !singleFile || documentTabs_ == nullptr
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "open"),
            Ui5Icons::open_folder(),
            [this, selectedItems]()
            {
                onOpen(selectedItems.front(), false);
            },
            !singleItem || !openerCaps_.canOpenFile
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openWith"),
            Ui5Icons::open_command_field(),
            [this, selectedItems]()
            {
                onOpen(selectedItems.front(), true);
            },
            !singleItem || !openerCaps_.canOpenFile
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openInFileManager"),
            Ui5Icons::show(),
            [this, selectedItems]()
            {
                onOpenInFileManager(selectedItems.front());
            },
            !singleItem || !openerCaps_.canOpenInFileManager
        ),
        Snc::PopupMenu::separator(),
    };

    items.insert(items.end(), remainingItems.begin(), remainingItems.end());
    std::ranges::move(favoriteMenuItems(selectedItems), std::back_inserter(items));
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "properties"),
            Ui5Icons::detail_view(),
            [this, selectedItems]()
            {
                onProperties(selectedItems.front());
            },
            !singleItem
        )
    );
    std::ranges::move(synchronizeMenuItems(selectedItems, otherSide), std::back_inserter(items));
    return items;
}

void LocalSideModel::onOpen(NuiFileExplorer::Item const& item, bool openWith)
{
    Log::info("Open item requested: {}. Open with: {}", item.name, openWith);
    const auto path = localPathOf(item);
    if (!path)
        return showPathRefused(language->get("localSideModel", "failedToOpenFile"), path.error());

    FileExplorer::openLocalFile(lifetime_, *confirmDialog_, *path, openWith);
}

void LocalSideModel::onOpenInEditor(NuiFileExplorer::Item const& item)
{
    openInEditor(
        item,
        EditorOpening::OpenInEditor,
        lifetime_.guarded(
            [this, item]()
            {
                if (const auto path = localPathOf(item); path)
                    FileExplorer::openLocalFile(lifetime_, *confirmDialog_, *path, false);
            }
        )
    );
}

void LocalSideModel::openInEditor(
    NuiFileExplorer::Item const& item,
    EditorOpening opening,
    std::function<void()> openExternally
)
{
    const auto path = localPathOf(item);
    if (!path)
        return showPathRefused(language->get("localSideModel", "failedToOpenFile"), path.error());
    documentTabs_->openLocal(*path, std::move(openExternally), opening);
}

void LocalSideModel::onOpenInFileManager(NuiFileExplorer::Item const& item)
{
    const auto path = localPathOf(item);
    if (!path)
        return showPathRefused(language->get("localSideModel", "openInFileManagerFailed"), path.error());
    const auto absolutePath = path->toUtf8();
    Log::info("Open in file manager requested: {}", absolutePath);

    Nui::RpcClient::callWithBackChannel(
        "RpcFilesystem::openInFileManager",
        lifetime_.guarded(
            [this](Nui::val val)
            {
                if (!val.hasOwnProperty("success"))
                {
                    Log::error("Invalid response from RpcFilesystem::openInFileManager");
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = language->get("localSideModel", "openInFileManagerFailed"),
                        .text = language->get("localSideModel", "invalidResponseFromBackend"),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                    return;
                }

                const auto success = val["success"].as<bool>();
                if (!success)
                {
                    const auto error = language->translate(val["error"].as<std::string>());
                    Log::error("Failed to open in file manager: {}", error);
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = language->get("localSideModel", "openInFileManagerFailed"),
                        .text = error,
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                    return;
                }
            }
        ),
        absolutePath
    );
}

void LocalSideModel::setFileTracking(FileTrackingPanel* fileTracking)
{
    fileTracking_ = fileTracking;
}

void LocalSideModel::setDocumentTabs(DocumentTabs* documentTabs)
{
    documentTabs_ = documentTabs;
}

std::expected<Paths::LocalPath, Paths::PathError> LocalSideModel::currentLocalPath() const
{
    return Paths::LocalPath::fromUtf8(listedPath_.generic_string());
}

std::expected<Paths::LocalPath, Paths::PathError> LocalSideModel::enteredLocalPath() const
{
    return Paths::LocalPath::fromUtf8(currentPath_.value().generic_string());
}

std::expected<std::string, Paths::PathError> LocalSideModel::itemPathText(NuiFileExplorer::Item const& item) const
{
    return localPathOf(item) >>=
        gimo::and_map(
            [](Paths::LocalPath const& path)
            {
                return path.toUtf8();
            }
        );
}

std::expected<Paths::LocalPath, Paths::PathError> LocalSideModel::localPathOf(NuiFileExplorer::Item const& item) const
{
    if (item.isParentLink)
        return std::unexpected(Paths::PathError{.reason = Paths::PathRejection::DotOrDotDot, .input = ".."});
    return item.nameSegment() >>=
        gimo::and_then(
            [](Paths::PathSegment const& segment)
            {
                return Paths::LocalPathSegment::make(segment);
            }
        ) |
        gimo::and_then(
            [&item](Paths::LocalPathSegment const&)
            {
                return Paths::LocalPath::fromUtf8(item.fullPath.generic_string());
            }
        );
}

void LocalSideModel::uploadQueue(RemoteOperationQueue* uploadQueue)
{
    // Replies of the server still under way would use it.
    if (uploadQueue_ && !uploadQueue)
        lifetime_.renew();
    uploadQueue_ = uploadQueue;
}

FileEngine* LocalSideModel::serverFiles() const
{
    return uploadQueue_ ? uploadQueue_->fileEngine().get() : nullptr;
}

bool LocalSideModel::canUpload() const
{
    if (uploadQueue_)
        return true;
    Log::error("Something was to be uploaded without a server.");
    return false;
}

void LocalSideModel::onTransferAsArchive(
    Paths::RemotePath const& directory,
    std::vector<NuiFileExplorer::Item> const& items,
    TargetCheck mayTransfer
)
{
    if (!canUpload())
        return;

    if (items.empty())
    {
        Log::error("No items selected for archive upload");
        return;
    }
    if (archiveTransferDialog_ == nullptr)
    {
        Log::error("ArchiveTransferDialog is not wired; cannot open archive upload dialog");
        return;
    }
    std::vector<Paths::LocalPath> localPaths;
    localPaths.reserve(items.size());
    for (auto const& item : items)
    {
        auto localPath = localPathOf(item);
        if (!localPath)
            return showPathRefused(language->get("localSideModel", "archiveUploadFailed"), localPath.error());
        localPaths.push_back(*std::move(localPath));
    }

    const auto defaultStem =
        items.size() == 1 ? items.front().name : language->get("fileExplorer", "archiveDefaultName");

    archiveTransferDialog_->open({
        .headerText = language->get("fileExplorer", "contextMenu", "uploadAsArchive"),
        .initialFileStem = defaultStem,
        .initialCodec = ArchiveCodec::Gzip,
        .askedBy = this,
        .onConfirm = lifetime_.guarded(
            [this, directory, mayTransfer = std::move(mayTransfer), paths = std::move(localPaths)](
                std::optional<ArchiveTransferResult> const& result
            ) mutable
            {
                if (!result)
                {
                    Log::info("Upload as Archive: user cancelled");
                    return;
                }

                if (mayTransfer && !mayTransfer())
                    return;

                const auto filename = fmt::format("{}.tar{}", result->fileStem, archiveCodecExtension(result->codec));
                auto archivePath = Paths::PathSegment::make(filename).transform(
                    [&directory](Paths::PathSegment const& segment)
                    {
                        return directory / segment;
                    }
                );
                if (!archivePath)
                    return showPathRefused(language->get("localSideModel", "archiveUploadFailed"), archivePath.error());
                const auto remotePath = *std::move(archivePath);

                uploadQueue_->enqueueArchiveUpload(
                    std::move(paths),
                    remotePath,
                    backendCompressionCode(result->codec),
                    result->compressionLevel,
                    result->xzExtreme,
                    /*mayOverwrite=*/false,
                    SharedData::OperationMode::Queued,
                    lifetime_.guarded(
                        [this, remotePath](std::optional<Ids::OperationId> const& opId, std::string const& info)
                        {
                            if (!opId)
                            {
                                Log::error("Archive upload failed to enqueue: {}", info);
                                confirmDialog_->open({
                                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                                    .headerText = language->get("localSideModel", "archiveUploadFailed"),
                                    .text = info,
                                    .buttons = ConfirmDialog::Button::Ok,
                                });
                                return;
                            }
                            Log::info(
                                "Archive upload queued as {} (destination {})", opId->value(), remotePath.value()
                            );
                        }
                    )
                );
            }
        ),
    });
}

void LocalSideModel::generatePathBoxSuggestions(
    std::filesystem::path const& path,
    int maxSuggestions,
    std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
)
{
    pathSuggestionCache_.generateSuggestions(
        path,
        maxSuggestions,
        [onResultsAvailable](std::vector<std::filesystem::path> const& suggestions)
        {
            onResultsAvailable(suggestions);
        }
    );
}