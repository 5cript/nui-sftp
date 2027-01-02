#include <frontend/file_explorer/remote_side_model.hpp>
#include <frontend/file_explorer/open_local_file.hpp>
#include <frontend/file_explorer/local_side_model.hpp>
#include <frontend/file_explorer/file_explorer_texts.hpp>
#include <frontend/file_explorer/place_names.hpp>
#include <frontend/file_explorer/transfer_candidates.hpp>
#include <frontend/session_components/remote_operation_queue.hpp>
#include <frontend/session_components/document_tabs.hpp>
#include <frontend/session_components/file_tracking.hpp>

#include <ui5-sap-icons/icons/document-text.hpp>
#include <ui5-sap-icons/icons/download.hpp>
#include <ui5-sap-icons/icons/upload.hpp>
#include <ui5-sap-icons/icons/open-folder.hpp>
#include <ui5-sap-icons/icons/open-command-field.hpp>
#include <ui5-sap-icons/icons/synchronize.hpp>
#include <ui5-sap-icons/icons/show.hpp>
#include <ui5-sap-icons/icons/detail-view.hpp>

#include <utility/language.hpp>
#include <utility/user_directories.hpp>
#include <nui-file-explorer/preprocessor.hpp>
#include <script-nui-components/popup_menu.hpp>
#include <log/log.hpp>
#include <ids/ids.hpp>
#include <shared_data/file_operations/operation_mode.hpp>

#include <nui/rpc.hpp>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <algorithm>
#include <iterator>
#include <source_location>
#include <utility>

using namespace std::string_literals;

// This should be an assertion, but assert failures are hard to debug in the frontend,
// log messages and noop is much easier to deal with.
#define CHECK_COMPLETE_RET(RETX) \
    do \
    { \
        if (!isComplete()) \
        { \
            auto loc = std::source_location::current(); \
            Log::error( \
                "SideModel is used before the setup is complete. ({}:{} {})", \
                loc.file_name(), \
                loc.line(), \
                loc.function_name() \
            ); \
            return RETX; \
        } \
    } while (false)

// This should be an assertion, but assert failures are hard to debug in the frontend,
// log messages and noop is much easier to deal with.
#define CHECK_COMPLETE() CHECK_COMPLETE_RET()

RemoteSideModel::RemoteSideModel(
    Persistence::UiOptions uiOptions,
    std::vector<std::string> initialFavorites,
    ConfirmDialog* confirmDialog,
    InputDialog* inputDialog,
    FilePropertyDialog* filePropertyDialog,
    ArchiveTransferDialog* archiveTransferDialog
)
    : MovingSideModel{std::move(uiOptions), confirmDialog, inputDialog, filePropertyDialog, archiveTransferDialog}
    , pathSuggestionCache_{
          [this](
              std::filesystem::path const& dirPath,
              std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
          )
          {
              CHECK_COMPLETE();

              fileEngine_->listDirectory(
                  dirPath,
                  lifetime_.guarded(
                      [this, onResultsAvailable = std::move(onResultsAvailable)](FileEngine::Listing entries)
                      {
                          if (!entries)
                          {
                              Log::error("Failed to list files from remote side: {}", entries.error().reason);
                              // The session tells of a lost connection itself.
                              if (!entries.error().isConnectionLost)
                                  confirmDialog_->open({
                                      .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                                      .headerText = "",
                                      .text = entries.error().reason,
                                      .buttons = ConfirmDialog::Button::Ok,
                                  });
                              onResultsAvailable({});
                              return;
                          }

                          std::vector<std::filesystem::path> listing{};
                          listing.reserve(entries->size());
                          for (auto&& entry : std::move(*entries))
                          {
                              if (entry.isDirectory())
                                  listing.emplace_back(std::move(entry).name);
                          }

                          onResultsAvailable(listing);
                      }
                  )
              );
          },
          0.,
      }
{
    setFavorites(initialFavorites);
}

std::vector<NuiFileExplorer::ContextMenuItem> RemoteSideModel::downloadMenuItems(
    std::vector<NuiFileExplorer::Item> const& selectedItems,
    NuiFileExplorer::OtherSide const& local
)
{
    namespace Snc = ScriptNuiComponents;

    auto* const target = dynamic_cast<LocalSideModel*>(local.model);
    if (!target)
        return {};
    const auto directory = target->enteredLocalPath();
    const bool canDownload = !selectedItems.empty() && directory;
    const auto noDirectoryHint =
        directory ? std::string{} : language->get("fileExplorer", "contextMenu", "noTransferTargetHint");

    std::vector<NuiFileExplorer::ContextMenuItem> items;
    if (!local.isShown && directory)
        items.push_back(transferTargetMenuItem("downloadTarget", directory->toUtf8()));
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "download"),
            Ui5Icons::download(),
            [this,
                selectedItems,
                directory,
                mayTransfer = checkOfEnteredDirectory(*target, language->get("remoteSideModel", "downloadFailed"))]()
            {
                confirmDownloads(selectedItems, *directory, mayTransfer);
            },
            !canDownload,
            /*shortcut=*/{},
            noDirectoryHint
        )
    );
    items.push_back(
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "downloadAsArchive"),
            Ui5Icons::download(),
            [this,
                selectedItems,
                directory,
                mayTransfer =
                    checkOfEnteredDirectory(*target, language->get("remoteSideModel", "archiveDownloadFailed"))]()
            {
                onTransferAsArchive(*directory, selectedItems, mayTransfer);
            },
            !canDownload || archiveTransferDialog_ == nullptr,
            /*shortcut=*/{},
            noDirectoryHint
        )
    );
    items.push_back(Snc::PopupMenu::separator());
    return items;
}

std::vector<NuiFileExplorer::ContextMenuItem> RemoteSideModel::contextMenuItems(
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
        std::ranges::move(downloadMenuItems(selectedItems, *otherSide), std::back_inserter(items));
    }

    // "Open" variants on the remote side ultimately route the downloaded file through the
    // local Opener (xdg-desktop-portal / ShellExecute), so gate them on the same capability
    // the LocalSideModel probes at startup.
    const bool canOpen = localModel_ ? localModel_->openerCapabilities().canOpenFile : true;

    const auto singleFile =
        singleItem && !selectedItems.front().isParentLink && !selectedItems.front().isDirectoryLike();
    const std::vector<NuiFileExplorer::ContextMenuItem> baseItems = {
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openInEditor"),
            Ui5Icons::document_text(),
            [this, selectedItems]()
            {
                onOpenInEditor(selectedItems.front());
            },
            !singleFile || documentTabs_ == nullptr || !documentTabs_->canOpenRemote()
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "open"),
            Ui5Icons::open_folder(),
            [this, selectedItems]()
            {
                onDownloadAndOpen(selectedItems.front(), false, false);
            },
            !singleItem || fileTracking_ == nullptr || !canOpen
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openWith"),
            Ui5Icons::open_command_field(),
            [this, selectedItems]()
            {
                onDownloadAndOpen(selectedItems.front(), true, false);
            },
            !singleItem || fileTracking_ == nullptr || !canOpen
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openAndWatch"),
            Ui5Icons::show(),
            [this, selectedItems]()
            {
                onDownloadAndOpen(selectedItems.front(), false, true);
            },
            !singleItem || fileTracking_ == nullptr || !canOpen,
            /*shortcut=*/{},
            language->get("fileExplorer", "contextMenu", "openAndWatchHint")
        ),
        Snc::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "openWithAndWatch"),
            Ui5Icons::show(),
            [this, selectedItems]()
            {
                onDownloadAndOpen(selectedItems.front(), true, true);
            },
            !singleItem || fileTracking_ == nullptr || !canOpen,
            /*shortcut=*/{},
            language->get("fileExplorer", "contextMenu", "openWithAndWatchHint")
        ),
        Snc::PopupMenu::separator(),
    };

    items.insert(items.end(), baseItems.begin(), baseItems.end());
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

void RemoteSideModel::setLocalModel(LocalSideModel* model)
{
    localModel_ = model;
}

void RemoteSideModel::setFileTracking(FileTrackingPanel* fileTracking)
{
    fileTracking_ = fileTracking;
}

void RemoteSideModel::setDocumentTabs(DocumentTabs* documentTabs)
{
    documentTabs_ = documentTabs;
}

void RemoteSideModel::onOpenInEditor(NuiFileExplorer::Item const& item)
{
    // Too large for the editor: offered to open externally, as Open does.
    openInEditor(
        item,
        EditorOpening::OpenInEditor,
        lifetime_.guarded(
            [this, item]()
            {
                onDownloadAndOpen(item, false, false);
            }
        )
    );
}

void RemoteSideModel::openInEditor(
    NuiFileExplorer::Item const& item,
    EditorOpening opening,
    std::function<void()> openExternally
)
{
    const auto remotePath = remotePathOf(item);
    if (!remotePath)
        return showPathRefused(language->get("remoteSideModel", "openInEditorFailedTitle"), remotePath.error());
    documentTabs_->openRemote(*remotePath, std::move(openExternally), opening);
}

std::expected<Paths::RemotePath, Paths::PathError> RemoteSideModel::currentRemotePath() const
{
    return Paths::RemotePath::make(listedPath_.generic_string());
}

std::expected<Paths::RemotePath, Paths::PathError> RemoteSideModel::enteredRemotePath() const
{
    return Paths::RemotePath::make(currentPath_.value().generic_string());
}

std::expected<Paths::RemotePath, Paths::PathError> RemoteSideModel::remotePathOf(NuiFileExplorer::Item const& item) const
{
    if (item.isParentLink)
        return std::unexpected(Paths::PathError{.reason = Paths::PathRejection::DotOrDotDot, .input = ".."});
    return item.nameSegment() >>=
        gimo::and_then(
            [&item](Paths::PathSegment const&)
            {
                return Paths::RemotePath::make(item.fullPath.generic_string());
            }
        );
}

std::optional<std::filesystem::path> RemoteSideModel::parentOf(std::filesystem::path const& directory) const
{
    return FileExplorer::parentOf<Paths::RemotePath>(directory.generic_string());
}

std::expected<std::string, Paths::PathError> RemoteSideModel::itemPathText(NuiFileExplorer::Item const& item) const
{
    return remotePathOf(item) >>=
        gimo::and_map(
            [](Paths::RemotePath const& path)
            {
                return path.value();
            }
        );
}

bool RemoteSideModel::isComplete() const
{
    return localModel_ != nullptr && remoteOperations_ != nullptr;
}

void RemoteSideModel::remoteOperations(RemoteOperationQueue* remoteOperations)
{
    // Replies of the server still under way would use it.
    if (remoteOperations_ && !remoteOperations)
    {
        lifetime_.renew();
        if (std::exchange(unconfirmedCopies_, 0u) > 0u)
            showCopyFailed(language->get("remoteSideModel", "copyNotConfirmed"));
    }
    remoteOperations_ = remoteOperations;
    fileEngine_ = remoteOperations ? remoteOperations->fileEngine() : nullptr;
}

void RemoteSideModel::onActivateItem(NuiFileExplorer::Item const& item)
{
    CHECK_COMPLETE();

    if (!item.isDirectoryLike())
    {
        auto openExternally = [this, item]()
        {
            const bool canOpen = localModel_ ? localModel_->openerCapabilities().canOpenFile : true;
            if (fileTracking_ != nullptr && canOpen)
                onDownloadAndOpen(item, false, false);
        };
        if (documentTabs_ != nullptr && documentTabs_->canOpenRemote() && documentTabs_->doubleClickTriesEditor(item))
            return openInEditor(item, EditorOpening::DoubleClick, lifetime_.guarded(std::move(openExternally)));
        return openExternally();
    }

    Log::debug("Remote onActivateItem: {}.", item.displayName());
    navigateInto(item);
}

void RemoteSideModel::onNewItem(NuiFileExplorer::Item::Type type)
{
    CHECK_COMPLETE();

    Log::info("New item requested: {}", static_cast<int>(type));
    promptNewItem<Paths::RemotePath>(
        type,
        [this, type](Paths::RemotePath const& path)
        {
            const bool isDirectory = type == NuiFileExplorer::Item::Type::Directory;
            auto onCreated = lifetime_.guarded(
                [this, isDirectory](bool success, std::string const& info)
                {
                    if (success)
                    {
                        announceFilesChanged();
                        return navigateTo(currentPath_.value());
                    }
                    Log::error("Failed to create {}: {}", isDirectory ? "directory" : "file", info);
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = isDirectory ? language->get("remoteSideModel", "createDirectoryFailedTitle")
                                                  : language->get("remoteSideModel", "createFileFailedTitle"),
                        .text = language->translate(info),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                }
            );
            if (isDirectory)
                return fileEngine_->createDirectory(path, std::move(onCreated));
            fileEngine_->createFile(path, std::move(onCreated));
        }
    );
}

void RemoteSideModel::onError(NuiFileExplorer::Error const& fileExplorerError)
{
    const auto error = fileExplorerErrorText(fileExplorerError);
    Log::error("File grid error (remote side): {}", error);
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("remoteSideModel", "fileGridError"),
        .text = error,
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void RemoteSideModel::askNonEmptyDirectoryDeletions(
    std::vector<Paths::RemotePath> confirmedToDelete,
    std::vector<Paths::RemotePath> nonEmpties,
    std::vector<Paths::RemotePath> filesAndEmptyDirs,
    std::size_t currentNonEmpty
)
{
    if (currentNonEmpty >= nonEmpties.size())
    {
        enqueueDeletes(std::move(confirmedToDelete), std::move(filesAndEmptyDirs));
        return;
    }

    const auto dir = nonEmpties[currentNonEmpty];

    confirmDialog_->open(
        {.styleVariant = ScriptNuiComponents::StyleVariant::Warning,
            .headerText = language->get("remoteSideModel", "nonEmptyDirectoriesFound"),
            .text = fmt::format(fmt::runtime(language->get("remoteSideModel", "nonEmptyDeleteAsk")), dir.value()),
            .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::None |
                ConfirmDialog::Button::All | ConfirmDialog::Button::Cancel,
            .focusButton = ConfirmDialog::Button::No,
            .askedBy = this,
            .onClose = lifetime_.guarded(
                [this,
                    confirmedToDelete = std::move(confirmedToDelete),
                    nonEmpties = std::move(nonEmpties),
                    filesAndEmptyDirs = std::move(filesAndEmptyDirs),
                    currentNonEmpty,
                    dir](std::optional<ConfirmDialog::Button> button) mutable
                {
                    if (button && button == ConfirmDialog::Button::Yes)
                    {
                        confirmedToDelete.push_back(dir);
                        askNonEmptyDirectoryDeletions(
                            std::move(confirmedToDelete),
                            std::move(nonEmpties),
                            std::move(filesAndEmptyDirs),
                            currentNonEmpty + 1
                        );
                        return;
                    }

                    if (button && button == ConfirmDialog::Button::All)
                    {
                        confirmedToDelete.insert(
                            confirmedToDelete.end(),
                            std::make_move_iterator(std::next(nonEmpties.begin(), currentNonEmpty)),
                            std::make_move_iterator(nonEmpties.end())
                        );
                        enqueueDeletes(std::move(confirmedToDelete), std::move(filesAndEmptyDirs));
                        return;
                    }

                    if (button && button == ConfirmDialog::Button::No)
                    {
                        askNonEmptyDirectoryDeletions(
                            std::move(confirmedToDelete),
                            std::move(nonEmpties),
                            std::move(filesAndEmptyDirs),
                            currentNonEmpty + 1
                        );
                        return;
                    }

                    if (button && button == ConfirmDialog::Button::None)
                    {
                        enqueueDeletes(std::move(confirmedToDelete), std::move(filesAndEmptyDirs));
                        return;
                    }

                    Log::info("User cancelled deletion of non-empty directories.");
                }
            )}
    );
}

void RemoteSideModel::enqueueDeletes(
    std::vector<Paths::RemotePath> nonEmpties,
    std::vector<Paths::RemotePath> filesAndEmptyDirs
)
{
    // The backend deletes an entry marked as directory with its content.
    std::vector<SharedData::BulkDeleteEntry> entries;
    entries.reserve(filesAndEmptyDirs.size() + nonEmpties.size());
    const auto append = [&entries](std::vector<Paths::RemotePath>& paths, bool isDirectory)
    {
        std::ranges::transform(
            paths,
            std::back_inserter(entries),
            [isDirectory](Paths::RemotePath& path)
            {
                return SharedData::BulkDeleteEntry{.target = std::move(path), .isDirectory = isDirectory};
            }
        );
    };
    append(filesAndEmptyDirs, false);
    append(nonEmpties, true);

    if (entries.empty())
        return;

    std::vector<std::string> targets;
    targets.reserve(entries.size());
    std::ranges::transform(
        entries,
        std::back_inserter(targets),
        [](SharedData::BulkDeleteEntry const& entry)
        {
            return entry.target.value();
        }
    );

    remoteOperations_->enqueueBulkDelete(
        std::move(entries),
        /*insertRefresh*/ true,
        SharedData::OperationMode::Queued,
        /*onBulkComplete*/ {},
        lifetime_.guarded(
            [this, targets = std::move(targets)](bool success, std::string const& info)
            {
                if (success)
                    markPendingDelete(targets);
                else
                {
                    Log::error("Bulk delete failed: {}", info);
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = language->get("remoteSideModel", "deleteFailed"),
                        .text = fmt::format(
                            fmt::runtime(language->get("remoteSideModel", "failedToCreateDeleteOperation")),
                            language->translate(info)
                        ),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                }
            }
        )
    );
}

void RemoteSideModel::onDelete(std::vector<NuiFileExplorer::Item> const& items)
{
    CHECK_COMPLETE();

    Log::info("Delete items requested: {}", items.size());

    if (items.empty())
    {
        Log::error("No items selected for deletion");
        return;
    }

    const auto confirmText = items.size() > 1
        ? fmt::format(fmt::runtime(language->get("remoteSideModel", "deleteMultipleConfirm")), items.size())
        : fmt::format(fmt::runtime(language->get("remoteSideModel", "deleteSingleConfirm")), items.front().name);

    confirmDialog_->open(
        {.styleVariant = ScriptNuiComponents::StyleVariant::Warning,
            .headerText = language->get("remoteSideModel", "deleteRemoteItemsQuestion"),
            .text = confirmText,
            .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
            .focusButton = ConfirmDialog::Button::No,
            .listItems = pathList(items),
            .askedBy = this,
            .onClose = lifetime_.guarded(
                [this, items](std::optional<ConfirmDialog::Button> button)
                {
                    if (!button || button != ConfirmDialog::Button::Yes)
                    {
                        Log::info("Delete items cancelled");
                        return;
                    }

                    std::vector<Paths::RemotePath> directories;
                    std::vector<Paths::RemotePath> files;
                    for (auto const& item : items)
                    {
                        // A name like "x/.." or ".." must not turn into another delete target.
                        auto path = remotePathOf(item);
                        if (!path)
                        {
                            Log::error("Refusing to delete '{}': not an item of the current directory.", item.name);
                            confirmDialog_->open({
                                .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                                .headerText = language->get("remoteSideModel", "deleteFailed"),
                                .text = fmt::format(
                                    fmt::runtime(language->get("remoteSideModel", "failedToDeleteItems")), item.name
                                ),
                                .buttons = ConfirmDialog::Button::Ok,
                            });
                            return;
                        }
                        if (item.type == NuiFileExplorer::Item::Type::Directory)
                            directories.push_back(*std::move(path));
                        else
                            files.push_back(*std::move(path));
                    }

                    Log::info("Deleting items");
                    fileEngine_->remove(
                        std::move(files),
                        std::move(directories),
                        lifetime_.guarded(
                            [this](bool success, std::string const& info)
                            {
                                if (!success)
                                {
                                    Log::error("Failed to delete files");
                                    confirmDialog_->open({
                                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                                        .headerText = language->get("remoteSideModel", "deleteFailed"),
                                        .text = fmt::format(
                                            fmt::runtime(language->get("remoteSideModel", "failedToDeleteItems")), info
                                        ),
                                        .buttons = ConfirmDialog::Button::Ok,
                                    });
                                    return;
                                }
                                // Refresh list from server:
                                onRefresh();
                            }
                        ),
                        lifetime_.guarded(
                            [this](
                                std::vector<Paths::RemotePath> filesAndEmptyDirs,
                                std::vector<Paths::RemotePath> nonEmpties
                            )
                            {
                                askNonEmptyDirectoryDeletions(
                                    {}, std::move(nonEmpties), std::move(filesAndEmptyDirs), 0
                                );
                            }
                        )
                    );
                }
            )}
    );
}

void RemoteSideModel::enqueueSingleDownload(
    SharedData::BulkDownloadEntry const& entry,
    bool allowOverwrite,
    bool insertRefresh
)
{
    remoteOperations_->enqueueDownload(
        entry.source,
        entry.destination,
        entry.sizeBytes,
        lifetime_.guarded(
            [this](std::optional<Ids::OperationId> const& opId, std::string const& info)
            {
                if (!opId)
                {
                    Log::error("Failed to create download operation: {}", info);
                    confirmDialog_->open({
                        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                        .headerText = language->get("remoteSideModel", "downloadFailed"),
                        .text = fmt::format(
                            fmt::runtime(language->get("remoteSideModel", "failedToCreateDownloadOperation")), info
                        ),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                    return;
                }
                Log::info("Download operation created with id: {}", opId->value());
            }
        ),
        allowOverwrite,
        insertRefresh
    );
}

void RemoteSideModel::enqueueDownloads(std::vector<SharedData::BulkDownloadEntry> accepted)
{
    // One file shows as a single transfer card with progress and resume, directories need the scan of a bulk.
    if (accepted.size() == 1 && !accepted.front().isDirectory)
        return enqueueSingleDownload(accepted.front(), accepted.front().mayOverwrite, true);
    remoteOperations_->enqueueBulkDownload(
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
                Log::error("Bulk download failed: {}", info);
                confirmDialog_->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("remoteSideModel", "downloadFailed"),
                    .text = fmt::format(
                        fmt::runtime(language->get("remoteSideModel", "failedToCreateDownloadOperation")), info
                    ),
                    .buttons = ConfirmDialog::Button::Ok,
                });
            }
        )
    );
}

void RemoteSideModel::onDropExternal(
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir,
    NuiFileExplorer::DropAction suggested,
    bool mayBeIncomplete
)
{
    if (!localModel_)
        return Log::error("Cannot upload dropped items: local model is not set");
    if (!mayBeIncomplete)
        return localModel_->onTransfer(*this, items, subDir);
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
        .headerText = language->get("sessionFrontend", "externalDropWebkitWarningTitle"),
        .text = language->get("sessionFrontend", "externalDropWebkitWarningText"),
        .buttons = ConfirmDialog::Button::Ok,
        .onClose = lifetime_.guarded(
            [this, items, subDir, suggested](std::optional<ConfirmDialog::Button>)
            {
                onDropExternal(items, subDir, suggested, false);
            }
        ),
    });
}

std::optional<NuiFileExplorer::DropHint> RemoteSideModel::dropHint(NuiFileExplorer::DraggedItems const& dragged) const
{
    using Origin = NuiFileExplorer::DraggedItems::Origin;

    if (dragged.origin == Origin::NoItem)
        return refusedDropHint();
    if (dragged.origin == Origin::SameKind)
        return dropHintWithinSide(dragged);
    const auto directory = targetDirectory(dragged.subDir);
    if (!directory)
        return std::nullopt;
    return dropHintTo(
        Ui5Icons::upload(), language->get("fileExplorer", "contextMenu", "uploadTarget"), directory->value()
    );
}

NuiFileExplorer::SideActions RemoteSideModel::actionsOnSide() const
{
    if (!remoteOperations_)
        return {};
    if (awaitsCapabilities_)
    {
        const auto reason = language->get("remoteSideModel", "capabilitiesUnknown");
        return {.moveRefusal = reason, .copyRefusal = reason};
    }
    if (!canMove_)
        return {};
    return {
        .move = true,
        .copy = canCopy_,
        .copyRefusal = canCopy_ ? std::string{} : language->get("remoteSideModel", "serverCannotCopy"),
    };
}

void RemoteSideModel::showActionRefused(NuiFileExplorer::DropAction action)
{
    const auto actions = actionsOnSide();
    showCopyFailed(action == NuiFileExplorer::DropAction::Move ? actions.moveRefusal : actions.copyRefusal);
}

void RemoteSideModel::onDirectoryListing(
    std::filesystem::path const& directory,
    std::optional<std::vector<SharedData::DirectoryEntry>> directoryEntries,
    std::string const& reason
)
{
    const auto isAnswered = directoryEntries.has_value();
    if (isAnswered)
        ++listingNotice_;
    MovingSideModel::onDirectoryListing(directory, std::move(directoryEntries), reason);
    if (const auto askAgain = isAnswered ? std::exchange(askAgain_, {}) : nullptr; askAgain)
        askAgain();
}

void RemoteSideModel::enqueueCopy(
    SharedData::RemoteCopyRequest request,
    std::function<void(std::optional<std::string> const& error)> onAck
)
{
    if (!remoteOperations_)
        return onAck(transferRefusal());
    ++unconfirmedCopies_;
    remoteOperations_->enqueueCopy(
        std::move(request),
        lifetime_.guarded(
            [this, onAck = std::move(onAck)](std::optional<std::string> const& error)
            {
                --unconfirmedCopies_;
                onAck(error);
            }
        )
    );
}

void RemoteSideModel::onTransfer(
    NuiFileExplorer::ISideModel& target,
    std::vector<NuiFileExplorer::Item> const& items,
    std::optional<std::string> const& subDir
)
{
    CHECK_COMPLETE();

    Log::info("Download items requested: {}", items.size());

    if (items.empty())
    {
        Log::error("No items selected for download");
        return;
    }
    auto const* const local = dynamic_cast<LocalSideModel*>(&target);
    if (!local)
        return Log::error("Only a local side takes downloads.");

    const auto destinationDirectory = local->currentLocalPath() >>= gimo::and_then(
        [&subDir](Paths::LocalPath const& directory)
        {
            return FileExplorer::targetDirectoryOf(directory, subDir);
        }
    );
    if (!destinationDirectory)
        return showPathRefused(language->get("remoteSideModel", "downloadFailed"), destinationDirectory.error());
    confirmDownloads(items, *destinationDirectory, {});
}

void RemoteSideModel::confirmDownloads(
    std::vector<NuiFileExplorer::Item> const& items,
    Paths::LocalPath const& directory,
    TargetCheck mayTransfer
)
{
    CHECK_COMPLETE();

    // A name this platform cannot hold is refused before anything is written.
    auto candidates = FileExplorer::transferCandidates<SharedData::BulkDownloadEntry>(
        items,
        [this](NuiFileExplorer::Item const& item)
        {
            return remotePathOf(item);
        },
        directory
    );
    if (!candidates)
        return showPathRefused(language->get("remoteSideModel", "downloadFailed"), candidates.error());

    confirmTransfer<SharedData::BulkDownloadEntry>(
        *std::move(candidates),
        {
            .headerText = language->get("remoteSideModel", "downloadItemsQuestion"),
            .singleText = language->get("remoteSideModel", "downloadConfirmIfSingle"),
            .multipleText = language->get("remoteSideModel", "downloadConfirmIfMultiple"),
            .destinationDirectory = directory.toUtf8(),
            .overwriteHeaderText = language->get("remoteSideModel", "fileAlreadyExistsOverwrite"),
            .overwriteText = language->get("remoteSideModel", "allowOverwritingFile"),
        },
        std::move(mayTransfer),
        lifetime_.guarded(
            [this](std::vector<SharedData::BulkDownloadEntry> accepted)
            {
                enqueueDownloads(std::move(accepted));
            }
        )
    );
}

void RemoteSideModel::onTransferAsArchive(
    Paths::LocalPath const& directory,
    std::vector<NuiFileExplorer::Item> const& items,
    TargetCheck mayTransfer
)
{
    CHECK_COMPLETE();

    if (items.empty())
    {
        Log::error("No items selected for archive download");
        return;
    }
    if (archiveTransferDialog_ == nullptr)
    {
        Log::error("ArchiveTransferDialog is not wired; cannot open archive download dialog");
        return;
    }
    // Root entries: files go straight in, directories are flattened on the
    // backend via a recursive SFTP listDirectory in the archive op's
    // prepareInStrand step. Symlinks and other non-regular / non-directory
    // types are logged and dropped there too.
    std::vector<SharedData::ArchiveDownloadRoot> roots;
    roots.reserve(items.size());
    for (auto const& item : items)
    {
        auto path = remotePathOf(item);
        if (!path)
            return showPathRefused(language->get("remoteSideModel", "archiveDownloadFailed"), path.error());
        roots.push_back(
            SharedData::ArchiveDownloadRoot{
                .path = *std::move(path),
                .entry = static_cast<SharedData::DirectoryEntry const&>(item),
            }
        );
    }

    const auto defaultStem =
        items.size() == 1 ? items.front().name : language->get("fileExplorer", "archiveDefaultName");

    archiveTransferDialog_->open({
        .headerText = language->get("fileExplorer", "contextMenu", "downloadAsArchive"),
        .initialFileStem = defaultStem,
        .initialCodec = ArchiveCodec::Gzip,
        .askedBy = this,
        .onConfirm = lifetime_.guarded(
            [this, directory, mayTransfer = std::move(mayTransfer), roots = std::move(roots)](
                std::optional<ArchiveTransferResult> const& result
            ) mutable
            {
                if (!result)
                {
                    Log::info("Download as Archive: user cancelled");
                    return;
                }

                if (mayTransfer && !mayTransfer())
                    return;

                const auto filename = fmt::format("{}.tar{}", result->fileStem, archiveCodecExtension(result->codec));
                auto archivePath = Paths::LocalPathSegment::make(filename) >>= gimo::and_map(
                    [&directory](Paths::LocalPathSegment const& segment)
                    {
                        return directory / segment;
                    }
                );
                if (!archivePath)
                    return showPathRefused(
                        language->get("remoteSideModel", "archiveDownloadFailed"), archivePath.error()
                    );
                const auto localPath = *std::move(archivePath);

                remoteOperations_->enqueueArchiveDownload(
                    std::move(roots),
                    localPath,
                    backendCompressionCode(result->codec),
                    result->compressionLevel,
                    result->xzExtreme,
                    /*mayOverwrite=*/false,
                    SharedData::OperationMode::Queued,
                    lifetime_.guarded(
                        [this, localPath](std::optional<Ids::OperationId> const& opId, std::string const& info)
                        {
                            if (!opId)
                            {
                                Log::error("Archive download failed to enqueue: {}", info);
                                confirmDialog_->open({
                                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                                    .headerText = language->get("remoteSideModel", "archiveDownloadFailed"),
                                    .text = info,
                                    .buttons = ConfirmDialog::Button::Ok,
                                });
                                return;
                            }
                            Log::info(
                                "Archive download queued as {} (destination {})", opId->value(), localPath.toUtf8()
                            );
                        }
                    )
                );
            }
        ),
    });
}

void RemoteSideModel::onRename(NuiFileExplorer::Item const& item)
{
    CHECK_COMPLETE();

    Log::info("Rename item requested: {}", item.name);
    // The item's own path: the explorer may already show another directory.
    promptRename(item, remotePathOf(item));
}

void RemoteSideModel::onProperties(NuiFileExplorer::Item const& item)
{
    CHECK_COMPLETE();

    Log::info("Properties requested: {}", item.name);

    const auto path = remotePathOf(item);
    filePropertyDialog_->open(
        static_cast<SharedData::DirectoryEntry const&>(item),
        path ? path->value() : std::string{item.displayName()},
        item.linkTarget.value_or(std::string{})
    );
}

void RemoteSideModel::listDirectory(std::filesystem::path const& path, WhenGone whenGone)
{
    CHECK_COMPLETE();
    const auto target = FileExplorer::navigationTarget<Paths::RemotePath>(path.generic_string());
    Log::info("Navigating to: {}", target);
    enter(target);
    fileEngine_->listDirectory(
        currentPath_.value(),
        lifetime_.guarded(
            [this, whenGone, directory = currentPath_.value()](FileEngine::Listing entries)
            {
                if (entries)
                    return onDirectoryListing(directory, *std::move(entries));
                if (entries.error().isGone && showParentOfGone(directory, whenGone))
                    return;
                if (entries.error().isConnectionLost)
                    return onListingCutOff(directory, entries.error().reason);
                onDirectoryListing(directory, std::nullopt, entries.error().reason);
            }
        )
    );
}

void RemoteSideModel::onListingCutOff(std::filesystem::path const& directory, std::string const& reason)
{
    Log::error("The connection was lost while '{}' was listed: {}", directory.generic_string(), reason);
    if (directory == currentPath_.value())
        revertNavigation();
    // The session tells of the loss a moment later and ends this side, a dialog would cover its Reconnect button.
    constexpr int noticeDelayMilliseconds = 5000;
    Nui::setTimeout(
        noticeDelayMilliseconds,
        lifetime_.guarded(
            [this, directory, reason, notice = ++listingNotice_]()
            {
                if (!isDisconnected_ && notice == listingNotice_)
                    showListingFailed(directory, reason);
            }
        ),
        lifetime_.guarded(
            [this](Nui::TimerHandle&& timer)
            {
                listingCutOffTimer_ = std::move(timer);
            }
        )
    );
}

void RemoteSideModel::generatePathBoxSuggestions(
    std::filesystem::path const& path,
    int maxSuggestions,
    std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
)
{
    CHECK_COMPLETE();
    pathSuggestionCache_.generateSuggestions(
        path,
        maxSuggestions,
        [onResultsAvailable, path](std::vector<std::filesystem::path> suggestions)
        {
            std::ranges::transform(
                suggestions,
                suggestions.begin(),
                [directory = path.parent_path()](std::filesystem::path const& suggestion)
                {
                    return directory / suggestion;
                }
            );
            onResultsAvailable(suggestions);
        }
    );
}

void RemoteSideModel::onDownloadAndOpen(NuiFileExplorer::Item const& item, bool openWith, bool watch)
{
    CHECK_COMPLETE();

    if (fileTracking_ == nullptr)
    {
        Log::error("File tracking panel is not available, cannot download/open file.");
        return;
    }
    const auto failedTitle = language->get("remoteSideModel", watch ? "openAndWatchFailedTitle" : "downloadFailed");
    const auto remotePath = remotePathOf(item);
    if (!remotePath)
        return showPathRefused(failedTitle, remotePath.error());
    fileTracking_->open(
        *remotePath,
        item.size,
        watch,
        lifetime_.guarded(
            [this, openWith](Ids::InstanceId const& instanceId, Paths::LocalPath const& localPath)
            {
                Log::info("FileTracking: opening {} (openWith={})", localPath.toUtf8(), openWith);
                FileExplorer::openLocalFile(
                    lifetime_, *confirmDialog_, localPath, openWith, discardWhenDeclined(instanceId, localPath)
                );
            }
        ),
        lifetime_.guarded(
            [this, failedTitle](std::string const& reason)
            {
                confirmDialog_->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = failedTitle,
                    .text = reason,
                    .buttons = ConfirmDialog::Button::Ok,
                });
            }
        )
    );
}

std::function<void()>
RemoteSideModel::discardWhenDeclined(Ids::InstanceId const& instanceId, Paths::LocalPath const& localPath)
{
    return [this, instanceId, localPath]()
    {
        if (fileTracking_ != nullptr)
            fileTracking_->discard(instanceId, localPath);
    };
}

// --- IPlacesProvider ---

SideModelSnapshot RemoteSideModel::snapshot() const
{
    auto snapshot = SideModel::snapshot();
    snapshot.places = places_;
    return snapshot;
}

void RemoteSideModel::showSnapshot(SideModelSnapshot const& snapshot)
{
    SideModel::showSnapshot(snapshot);
    places_ = snapshot.places.value_or(RemotePlaces{});
}

void RemoteSideModel::setRemoteHome(std::filesystem::path home, bool readUserDirectories)
{
    places_ = {.home = std::move(home), .readUserDirectories = readUserDirectories};
}

void RemoteSideModel::requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback)
{
    // Without the server only what is known already can be told.
    if (places_.home.empty() || places_.known || !isComplete())
        return callback(places_.entries());

    pendingPlacesRequests_.push_back(std::move(callback));
    if (pendingPlacesRequests_.size() > 1)
        return;
    if (!places_.readUserDirectories)
        return placesFromHomeListing();

    fileEngine_->userDirectories(
        places_.home,
        lifetime_.guarded(
            [this, home = places_.home](
                std::optional<std::vector<std::pair<std::string, std::filesystem::path>>> const& directories,
                std::string const&
            )
            {
                if (home != places_.home)
                    return retryPlacesRequests();
                if (!directories || directories->empty())
                    return placesFromHomeListing();

                places_.known.emplace();
                for (auto const& place : Utility::defaultPlaces)
                {
                    if (place.userDirectoryName.empty())
                        continue;
                    const auto directory = std::ranges::find(
                        *directories, place.userDirectoryName, &std::pair<std::string, std::filesystem::path>::first
                    );
                    if (directory != directories->end())
                        places_.known->emplace_back(std::string{place.kind}, directory->second);
                }
                finishPlacesRequests();
            }
        )
    );
}

void RemoteSideModel::placesFromHomeListing()
{
    fileEngine_->listDirectory(
        places_.home,
        lifetime_.guarded(
            [this, home = places_.home](FileEngine::Listing const& entries)
            {
                if (home != places_.home)
                    return retryPlacesRequests();
                if (!entries)
                {
                    Log::warn(
                        "Failed to list the remote home directory for the default places: {}", entries.error().reason
                    );
                    return finishPlacesRequests();
                }

                places_.known.emplace();
                for (auto const& place : Utility::defaultPlaces)
                {
                    const auto exists = std::ranges::any_of(
                        *entries,
                        [&place](SharedData::DirectoryEntry const& entry)
                        {
                            const bool isDirectory = entry.isDirectory() ||
                                (entry.resolvedTarget != nullptr && entry.resolvedTarget->isDirectory());
                            return isDirectory && entry.name == place.directoryName;
                        }
                    );
                    if (exists)
                        places_.known->emplace_back(std::string{place.kind}, places_.home / place.directoryName);
                }
                finishPlacesRequests();
            }
        )
    );
}

void RemoteSideModel::finishPlacesRequests()
{
    const auto entries = places_.entries();
    for (auto const& pending : std::exchange(pendingPlacesRequests_, {}))
        pending(entries);
}

void RemoteSideModel::retryPlacesRequests()
{
    for (auto& pending : std::exchange(pendingPlacesRequests_, {}))
        requestDefaultPlaces(std::move(pending));
}
