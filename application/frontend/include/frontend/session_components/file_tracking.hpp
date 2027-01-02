#pragma once

#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/session_components/file_tracking/tracking_snapshot.hpp>
#include <ids/ids.hpp>
#include <paths/paths.hpp>
#include <shared_data/documents/document_backup.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief The File Tracking panel of a session: the outliner of its watches, orphaned copies and local copies of
 *        documents beside the detail of the selected one. Shows the file tracker that lives in the backend as
 * "FileTracker::<sessionId>", forwards what the user asks for and decides nothing. Also drives the attention of its
 * dock tab.
 */
class FileTrackingPanel
{
  public:
    /** @brief For the session that replaces this one, see SessionParts. */
    using Snapshot = FileTracking::TrackingSnapshot;

    /**
     * @brief What the panel does with the local copies of documents, filled by the session.
     */
    struct BackupActions
    {
        /** @brief Whether this session reaches the server of a copy, so Open restores it here. */
        std::function<bool(SharedData::DocumentBackup const& backup)> canOpen{};
        /** @brief Open of a copy that canOpen allows. */
        std::function<void(SharedData::DocumentBackup const& backup)> open{};
        /** @brief Delete Copy, once confirmed. @p onRemoved hears the error, nothing when the copy is gone. */
        std::function<void(
            Ids::DocumentBackupId const& backupId,
            std::function<void(std::optional<std::string> const& error)> onRemoved
        )>
            remove{};
    };

    struct Params
    {
        /** @brief Asks before deleting orphaned copies and shows errors of opening local items. */
        ConfirmDialog* confirmDialog = nullptr;
        /** @brief The session's layout id, naming its dock panel for the tab attention. */
        std::string sessionLayoutId = {};
    };

    explicit FileTrackingPanel(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(FileTrackingPanel);

    /**
     * @brief Shows the tracker of the session @p sessionId from now on.
     */
    void activate(Ids::SessionId sessionId);

    /**
     * @brief What the panel shows, for the one of the session that replaces this one.
     */
    FileTracking::TrackingSnapshot snapshot() const;

    /**
     * @brief Shows @p snapshot until activate().
     */
    void showSnapshot(FileTracking::TrackingSnapshot const& snapshot);

    /**
     * @brief Shows nothing any more, the session has ended.
     */
    void deactivate();

    /**
     * @brief Asks the tracker to download @p remotePath into a directory of its own, and to watch it there when
     *        @p watch is set. @p onOpened gets the copy, @p onRefused the translated reason when there is none.
     *        Neither is called when the download did not end well, its card in the queue tells why.
     */
    void open(
        Paths::RemotePath const& remotePath,
        std::uint64_t sizeBytes,
        bool watch,
        std::function<void(Ids::InstanceId const& instanceId, Paths::LocalPath const& localPath)> onOpened,
        std::function<void(std::string const& reason)> onRefused
    );

    /**
     * @brief Asks the tracker whether @p item could be uploaded into @p directory and watched now, before the user is
     *        asked anything about the upload. @p onWatchable gets the item canonical, as the watch will report it;
     *        @p onRefused gets the translated reason.
     */
    void checkUploadAndWatch(
        Paths::LocalPath const& item,
        Paths::RemotePath const& directory,
        std::function<void(Paths::LocalPath const& canonicalItem)> onWatchable,
        std::function<void(std::string const& reason)> onRefused
    );

    /**
     * @brief Asks the tracker to watch @p item, upload it to @p remotePath and mirror its changes from then on.
     *        @p onRefused gets the translated reason when it does not.
     */
    void uploadAndWatch(
        Paths::LocalPath const& item,
        Paths::RemotePath const& remotePath,
        std::function<void(std::string const& reason)> onRefused
    );

    /**
     * @brief Asks the tracker to remove @p localPath, a download of the instance @p instanceId the user decided not to
     *        open, with its watch.
     */
    void discard(Ids::InstanceId const& instanceId, Paths::LocalPath const& localPath);

    /**
     * @brief What Reveal on Server does: shows @p path in the session's remote file explorer side.
     */
    void setRevealOnServer(std::function<void(Paths::RemotePath const& path)> revealOnServer);

    /**
     * @brief What Show in Editor and Close of a document's entry do, see TrackingActions.
     */
    void setDocumentActions(
        std::function<void(Ids::DocumentId const& documentId)> showDocument,
        std::function<void(Ids::DocumentId const& documentId)> closeDocument
    );

    /**
     * @brief What Open and Delete Copy of a local copy of a document do.
     */
    void setBackupActions(BackupActions actions);

    /**
     * @brief Lists @p backups, the local copies of documents, asking BackupActions::canOpen of each.
     */
    void showBackups(std::vector<SharedData::DocumentBackup> backups);

    /**
     * @brief The user activated the dock tab: jumps to the newest conflict when conflicts arrived since the last
     *        jump. Does not sync.
     */
    void onTabActivated();

    Nui::ElementRenderer operator()();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
