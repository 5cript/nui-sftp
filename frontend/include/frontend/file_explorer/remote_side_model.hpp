#pragma once

#include <frontend/file_explorer/moving_side_model.hpp>
#include <frontend/session_components/editor_opening.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/terminal/file_engine.hpp>
#include <persistence/state_holder.hpp>
#include <shared_data/file_operations/remote_copy_request.hpp>

#include <nui-file-explorer/side_model_interface.hpp>
#include <nui-file-explorer/places_provider_interface.hpp>
#include <nui-file-explorer/path_suggestion_cache.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/api/timer.hpp>
#include <paths/paths.hpp>

#include <expected>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class DocumentTabs;
class FileTrackingPanel;
class RemoteOperationQueue;
class LocalSideModel;

class RemoteSideModel
    : public MovingSideModel<SharedData::RemoteCopyRequest>
    , public NuiFileExplorer::IPlacesProvider
{
  public:
    RemoteSideModel(
        Persistence::UiOptions uiOptions,
        std::vector<std::string> initialFavorites,
        ConfirmDialog* confirmDialog,
        InputDialog* inputDialog,
        FilePropertyDialog* filePropertyDialog,
        ArchiveTransferDialog* archiveTransferDialog
    );

    // --- IPlacesProvider ---
    NuiFileExplorer::IPlacesProvider* placesProvider() override
    {
        return this;
    }
    void requestDefaultPlaces(std::function<void(std::vector<PlaceEntry>)> callback) override;

    /**
     * @brief Sets the remote home directory the default places are derived from.
     *
     * @param home The remote home directory.
     * @param readUserDirectories Whether the places come from the user-dirs.dirs file of the server when it has one.
     */
    void setRemoteHome(std::filesystem::path home, bool readUserDirectories);

    SideModelSnapshot snapshot() const override;
    void showSnapshot(SideModelSnapshot const& snapshot) override;

    void onActivateItem(NuiFileExplorer::Item const& item) override;
    void onNewItem(NuiFileExplorer::Item::Type type) override;
    void onDelete(std::vector<NuiFileExplorer::Item> const& items) override;
    void onTransfer(
        NuiFileExplorer::ISideModel& target,
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir
    ) override;

    /**
     * @brief Asks for the name, codec and level of an archive and queues a download of @p items packed into one
     *        tar archive in @p directory, unless @p mayTransfer refuses after that.
     */
    void onTransferAsArchive(
        Paths::LocalPath const& directory,
        std::vector<NuiFileExplorer::Item> const& items,
        TargetCheck mayTransfer
    );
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
    /**
     * @brief Nothing before the server said what it can do, see awaitCapabilities() and allowMoves(). One that cannot
     *        copy still moves, by renaming.
     */
    NuiFileExplorer::SideActions actionsOnSide() const override;
    void showActionRefused(NuiFileExplorer::DropAction action) override;
    std::optional<NuiFileExplorer::DropHint> dropHint(NuiFileExplorer::DraggedItems const& dragged) const override;
    void onRename(NuiFileExplorer::Item const& item) override;
    void onProperties(NuiFileExplorer::Item const& item) override;
    void onError(NuiFileExplorer::Error const& error) override;

    SideOrigin origin() const override
    {
        return SideOrigin::Remote;
    }
    /**
     * @brief Sets the local side that knows how files open on this machine and that uploads what the desktop drops
     *        here.
     */
    void setLocalModel(LocalSideModel* model);
    std::optional<std::filesystem::path> parentOf(std::filesystem::path const& directory) const override;

    /**
     * @brief The directory the shown items were listed from, an error before the first listing.
     */
    std::expected<Paths::RemotePath, Paths::PathError> currentRemotePath() const;

    /**
     * @brief The directory the user went to last, also while its listing still loads. The context menu transfers into
     *        it. An error before the first one, and the listed directory again once it could not be opened.
     */
    std::expected<Paths::RemotePath, Paths::PathError> enteredRemotePath() const;
    void setFileTracking(FileTrackingPanel* fileTracking);
    void setDocumentTabs(DocumentTabs* documentTabs);

    /**
     * @brief The operations on the server and its file system, nullptr once the connection is gone.
     */
    void remoteOperations(RemoteOperationQueue* remoteOperations);

    /**
     * @brief The server was asked what it can do. Until allowMoves() the side says that it does not know yet.
     */
    void awaitCapabilities()
    {
        awaitsCapabilities_ = true;
    }

    /**
     * @brief The server did not say what it can do. @p askAgain runs once, after the next listing that arrives.
     */
    void retryCapabilities(std::function<void()> askAgain)
    {
        askAgain_ = std::move(askAgain);
    }

    /**
     * @brief Lets items be moved within the server, and copied with @p canCopy.
     */
    void allowMoves(bool canCopy)
    {
        awaitsCapabilities_ = false;
        askAgain_ = {};
        canMove_ = true;
        canCopy_ = canCopy;
    }

    void generatePathBoxSuggestions(
        std::filesystem::path const& path,
        int maxSuggestions,
        std::function<void(std::vector<std::filesystem::path> const&)> onResultsAvailable
    ) override;

  protected:
    void onDirectoryListing(
        std::filesystem::path const& directory,
        std::optional<std::vector<SharedData::DirectoryEntry>> directoryEntries,
        std::string const& reason = {}
    ) override;

  private:
    void listDirectory(std::filesystem::path const& path, WhenGone whenGone) override;

    /**
     * @brief The connection was lost before the listing of @p directory came. Only tells the user when the session does
     *        not notice the loss itself.
     */
    void onListingCutOff(std::filesystem::path const& directory, std::string const& reason);

    /**
     * @brief Where @p item is on the server, below the directory it was listed from. A listed name that is no
     *        single path segment, like "..", names no item.
     */
    std::expected<Paths::RemotePath, Paths::PathError> remotePathOf(NuiFileExplorer::Item const& item) const;

    std::expected<Paths::RemotePath, Paths::PathError> pathOf(NuiFileExplorer::Item const& item) const override
    {
        return remotePathOf(item);
    }

    void enqueueCopy(
        SharedData::RemoteCopyRequest request,
        std::function<void(std::optional<std::string> const& error)> onAck
    ) override;

    std::expected<std::string, Paths::PathError> itemPathText(NuiFileExplorer::Item const& item) const override;

    FileEngine* serverFiles() const override
    {
        return fileEngine_.get();
    }

    /**
     * @brief Whether the side can ask its server.
     */
    bool isComplete() const;

    /**
     * @brief The context menu entries that download @p selectedItems to @p local, with the separator after them. None
     *        unless it is a local side.
     */
    std::vector<NuiFileExplorer::ContextMenuItem>
    downloadMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems, NuiFileExplorer::OtherSide const& local);

    /**
     * @brief Asks the user to download @p items into @p directory and to replace what exists there, then queues them
     *        unless @p mayTransfer refuses.
     */
    void confirmDownloads(
        std::vector<NuiFileExplorer::Item> const& items,
        Paths::LocalPath const& directory,
        TargetCheck mayTransfer
    );

    /**
     * @brief Queues the downloads the user accepted, a single file as a transfer of its own.
     */
    void enqueueDownloads(std::vector<SharedData::BulkDownloadEntry> accepted);

    void enqueueSingleDownload(SharedData::BulkDownloadEntry const& entry, bool allowOverwrite, bool insertRefresh);

    void askNonEmptyDirectoryDeletions(
        std::vector<Paths::RemotePath> confirmedToDelete,
        std::vector<Paths::RemotePath> nonEmpties,
        std::vector<Paths::RemotePath> filesAndEmptyDirs,
        std::size_t currentNonEmpty
    );

    void
    enqueueDeletes(std::vector<Paths::RemotePath> nonEmpties, std::vector<Paths::RemotePath> filesAndEmptyDirs);

    /**
     * @brief Has the file tracker download @p item into a directory of its own and opens it, with @p watch the
     *        tracker also uploads it again when it changes.
     */
    void onDownloadAndOpen(NuiFileExplorer::Item const& item, bool openWith, bool watch);
    void onOpenInEditor(NuiFileExplorer::Item const& item);
    /**
     * @brief Opens @p item in a document tab of the session. A file too large for it goes through @p openExternally
     *        after a question, one the editor does not take on a double click without one.
     */
    void openInEditor(NuiFileExplorer::Item const& item, EditorOpening opening, std::function<void()> openExternally);
    /**
     * @brief What happens when the user decides not to open the download @p localPath of the instance
     *        @p instanceId: the download is removed and its watch ends, see FileTrackingPanel::discard.
     */
    std::function<void()> discardWhenDeclined(Ids::InstanceId const& instanceId, Paths::LocalPath const& localPath);

  private:
    void placesFromHomeListing();
    void finishPlacesRequests();
    /**
     * @brief Requests the places again for pending requests that were made for a previous home.
     */
    void retryPlacesRequests();

  private:
    RemotePlaces places_{};
    /**
     * @brief Requests waiting for the places request in flight.
     */
    std::vector<std::function<void(std::vector<PlaceEntry>)>> pendingPlacesRequests_;
    LocalSideModel* localModel_{nullptr};
    RemoteOperationQueue* remoteOperations_{nullptr};
    std::shared_ptr<FileEngine> fileEngine_{};
    bool awaitsCapabilities_{false};
    std::function<void()> askAgain_{};
    /** @brief Copies and moves the backend did not confirm yet. */
    std::size_t unconfirmedCopies_{0u};
    bool canMove_{false};
    bool canCopy_{false};
    Nui::TimerHandle listingCutOffTimer_{};
    /** @brief The notice onListingCutOff() still has to give, a newer one or a listing that came makes it stale. */
    std::uint64_t listingNotice_{0u};
    FileTrackingPanel* fileTracking_{nullptr};
    DocumentTabs* documentTabs_{nullptr};
    NuiFileExplorer::PathSuggestionCache pathSuggestionCache_;
};