#pragma once

#include <frontend/file_explorer/side_model.hpp>
#include <frontend/session_components/editor_opening.hpp>
#include <shared_data/file_operations/bulk_transfer_request.hpp>
#include <shared_data/file_operations/local_copy_request.hpp>
#include <shared_data/opener_capabilities.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <persistence/state_holder.hpp>

#include <nui-file-explorer/side_model_interface.hpp>
#include <nui-file-explorer/places_provider_interface.hpp>
#include <nui-file-explorer/path_suggestion_cache.hpp>

#include <nui/event_system/observed_value.hpp>
#include <paths/paths.hpp>

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileTrackingPanel;
class RemoteOperationQueue;
class DocumentTabs;

class LocalSideModel
    : public SideModel
    , public NuiFileExplorer::IPlacesProvider
    , public NuiFileExplorer::IDrivesProvider
{
  public:
    /**
     * @param firstSide The first local side when this is the second one of a file explorer. They share the favorites.
     */
    LocalSideModel(
        Persistence::UiOptions uiOptions,
        ConfirmDialog* confirmDialog,
        InputDialog* inputDialog,
        FilePropertyDialog* filePropertyDialog,
        ArchiveTransferDialog* archiveTransferDialog,
        LocalSideModel const* firstSide = nullptr
    );

    // --- IPlacesProvider ---
    NuiFileExplorer::IPlacesProvider* placesProvider() override
    {
        return this;
    }
    void requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback) override;

    bool showRootEntry() const override;

    // --- IDrivesProvider ---
    NuiFileExplorer::IDrivesProvider* drivesProvider() override;
    void requestDrives(std::function<void(std::vector<PlaceEntry>)> callback) override;

    void onActivateItem(NuiFileExplorer::Item const& item) override;
    void onNewItem(NuiFileExplorer::Item::Type type) override;
    /**
     * @brief Lists the shown directory again. One that is gone, as after deleting or moving it on another side, is left
     *        for the nearest parent that is still there.
     */
    void onOutdated() override;
    void onDelete(std::vector<NuiFileExplorer::Item> const& items) override;
    void onTransfer(
        NuiFileExplorer::ISideModel& target,
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir
    ) override;

    /**
     * @brief Asks for the name, codec and level of an archive and queues an upload of @p items packed into one
     *        tar archive in @p directory, unless @p mayTransfer refuses after that.
     */
    void onTransferAsArchive(
        Paths::RemotePath const& directory,
        std::vector<NuiFileExplorer::Item> const& items,
        TargetCheck mayTransfer
    );

    /**
     * @brief Uploads @p item into @p directory and watches it, so its changes go to the server too. A watch never
     *        overlaps another one, locally or on the server, such an item is refused before anything is uploaded. So
     *        is one @p mayTransfer refuses.
     */
    void
    onUploadAndWatch(NuiFileExplorer::Item const& item, Paths::RemotePath const& directory, TargetCheck mayTransfer);
    std::vector<NuiFileExplorer::ContextMenuItem> contextMenuItems(
        std::vector<NuiFileExplorer::Item> const& selectedItems,
        std::optional<NuiFileExplorer::OtherSide> const& otherSide
    ) override;
    void onDropExternal(
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir,
        NuiFileExplorer::DropAction suggested,
        bool mayBeIncomplete
    ) override;
    NuiFileExplorer::SideActions actionsOnSide() const override
    {
        return {.move = true, .copy = true};
    }

    /**
     * @brief Asks whether to move or copy @p items into the listed directory, or its subdirectory @p subDir, the
     *        button of @p suggested first in focus. Items dropped where they already are need no question for a
     *        move, nothing happens.
     */
    void onDropOnSide(
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir,
        NuiFileExplorer::DropAction suggested
    ) override;

    /**
     * @brief Moves or copies @p items into the listed directory, or its subdirectory @p subDir, asking only about
     *        destinations that exist. @p onQueued runs once the backend queued them.
     */
    void onPasteOnSide(
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir,
        NuiFileExplorer::DropAction action,
        std::function<void()> onQueued
    ) override;

    std::optional<NuiFileExplorer::DropHint> dropHint(NuiFileExplorer::DraggedItems const& dragged) const override;
    void onRename(NuiFileExplorer::Item const& item) override;
    void onProperties(NuiFileExplorer::Item const& item) override;
    void onError(NuiFileExplorer::Error const& error) override;
    void onOpen(NuiFileExplorer::Item const& item, bool openWith);

    /**
     * @brief Opens @p item in a document tab of the session, a file too large for it externally if the user wants.
     */
    void onOpenInEditor(NuiFileExplorer::Item const& item);

    /**
     * @brief Opens @p item in a document tab of the session. A file too large for it goes through @p openExternally
     *        after a question, one the editor does not take on a double click without one.
     */
    void openInEditor(NuiFileExplorer::Item const& item, EditorOpening opening, std::function<void()> openExternally);

    /**
     *  @brief Reveal @p item in the native file manager. Opens the parent directory with the item
     *         highlighted for files, or opens the directory itself for directories.
     */
    void onOpenInFileManager(NuiFileExplorer::Item const& item);

    SideOrigin origin() const override
    {
        return SideOrigin::Local;
    }
    SharedData::OpenerCapabilities openerCapabilities() const override
    {
        return openerCaps_;
    }
    void setFileTracking(FileTrackingPanel* fileTracking);
    void setDocumentTabs(DocumentTabs* documentTabs);

    /**
     * @brief The directory the shown items were listed from, an error before the first listing.
     */
    std::expected<Paths::LocalPath, Paths::PathError> currentLocalPath() const;

    /**
     * @brief The directory the user went to last, also while its listing still loads. The context menu transfers into
     *        it. An error before the first one, and the listed directory again once it could not be opened.
     */
    std::expected<Paths::LocalPath, Paths::PathError> enteredLocalPath() const;

    /**
     * @brief Takes the uploads, nullptr without a connection.
     */
    void uploadQueue(RemoteOperationQueue* uploadQueue);
    void navigateTo(std::filesystem::path const& path) override;
    /**
     * @brief Shows the next parent that still exists when @p directory is gone.
     */
    void openRestoredDirectory(std::filesystem::path const& directory) override;
    std::optional<std::filesystem::path> parentOf(std::filesystem::path const& directory) const override;

    void generatePathBoxSuggestions(
        std::filesystem::path const& path,
        int maxSuggestions,
        std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
    ) override;

  private:
    /**
     * @brief Where @p item is: a listed item below the directory it was listed from, a dropped one at its own
     *        absolute path. A listed name that is no single path segment, like "..", names no item.
     */
    std::expected<Paths::LocalPath, Paths::PathError> localPathOf(NuiFileExplorer::Item const& item) const;

    std::expected<std::string, Paths::PathError> itemPathText(NuiFileExplorer::Item const& item) const override;

    FileEngine* serverFiles() const override;

    /**
     * @brief Whether there is a server to upload to. Says so in the log when there is none.
     */
    bool canUpload() const;

    /**
     * @brief The entries that upload to a server the session lost, all disabled and with the reason.
     */
    std::vector<NuiFileExplorer::ContextMenuItem> refusedUploadMenuItems() const;

    /**
     * @brief The context menu entries that upload @p selectedItems to @p remote, with the separator after them. None
     *        unless it is a remote side.
     */
    std::vector<NuiFileExplorer::ContextMenuItem>
    uploadMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems, NuiFileExplorer::OtherSide const& remote);

    /**
     * @brief Asks the user to upload @p items into @p directory and to replace what exists there. @p onAccepted gets
     *        the uploads the user agreed to, unless @p mayTransfer refuses.
     * @param sourceOf The local path that is uploaded for an item, the upload carries its name.
     */
    void confirmUploads(
        std::vector<NuiFileExplorer::Item> const& items,
        Paths::RemotePath const& directory,
        std::function<std::expected<Paths::LocalPath, Paths::PathError>(NuiFileExplorer::Item const&)> const& sourceOf,
        TargetCheck mayTransfer,
        std::function<void(std::vector<SharedData::BulkUploadEntry>)> onAccepted
    );

    /**
     * @brief Asks the user to upload @p items into @p directory and queues what they accept, unless @p mayTransfer
     *        refuses.
     */
    void uploadInto(
        std::vector<NuiFileExplorer::Item> const& items,
        Paths::RemotePath const& directory,
        TargetCheck mayTransfer
    );

    /**
     * @brief Queues the uploads the user accepted, a single file as a transfer of its own.
     */
    void enqueueUploads(std::vector<SharedData::BulkUploadEntry> accepted);

    void enqueueSingleUpload(SharedData::BulkUploadEntry const& entry, bool allowOverwrite, bool insertRefresh);

    /**
     * @brief The entries that copy or move @p items into the listed directory, or its subdirectory @p subDir.
     */
    std::expected<std::vector<SharedData::LocalCopyEntry>, Paths::PathError>
    localCopyCandidates(std::vector<NuiFileExplorer::Item> const& items, std::optional<std::string> const& subDir) const;

    /**
     * @brief Whether every one of @p candidates is already where it would go.
     */
    static bool areInPlace(std::vector<SharedData::LocalCopyEntry> const& candidates);

    /**
     * @brief The first directory among @p candidates that would go into itself, the end when none would.
     */
    static std::vector<SharedData::LocalCopyEntry>::const_iterator
    findIntoItself(std::vector<SharedData::LocalCopyEntry> const& candidates);

    /**
     * @brief Copies or moves @p candidates in the local operation queue after asking about each existing
     *        destination. A move of an item to where it is does nothing, a copy of it is put next to it under a free
     *        name. @p onQueued runs once the backend queued them.
     */
    void copyOrMove(
        std::vector<SharedData::LocalCopyEntry> candidates,
        NuiFileExplorer::DropAction action,
        std::function<void()> onQueued = {}
    );

    /**
     * @brief Shows why copying or moving local items did not start.
     */
    void showCopyFailed(std::string const& reason);

    /**
     * @brief Creates the item at @p path through the backend @p function, which takes the path as @p pathArgument,
     *        shows the listing again on success and the failure under @p failedTitle otherwise.
     */
    void createItem(char const* function, char const* pathArgument, Paths::LocalPath const& path, std::string failedTitle);

    /**
     * @brief Deletes @p targets through the backend at once, each item by itself, and refreshes the listing.
     */
    void deleteFilesDirectly(std::vector<Paths::LocalPath> const& targets);

    /**
     * @brief Shows why deleting local items failed.
     */
    void showDeleteFailed(std::string const& reason);

  private:
    /**
     * @brief What a listing does when its directory does not exist.
     */
    enum class WhenGone
    {
        ShowError,
        ShowParent
    };

    /**
     * @brief Navigates to @p path. Any other failure than a missing directory shows the error and stays.
     */
    void listDirectory(std::filesystem::path const& path, WhenGone whenGone);

    /**
     *  @brief Ask the backend once which external-open operations the platform can perform
     *         (xdg-desktop-portal probe on Linux). The result is stashed in @ref openerCaps_
     *         and drives the context menu's disabled-state. On failure a one-shot warning
     *         dialog is opened via @ref confirmDialog_.
     */
    void probeOpenerCapabilities();

    RemoteOperationQueue* uploadQueue_{nullptr};
    FileTrackingPanel* fileTracking_{nullptr};
    DocumentTabs* documentTabs_{nullptr};
    NuiFileExplorer::PathSuggestionCache pathSuggestionCache_;
    SharedData::OpenerCapabilities openerCaps_{};
};