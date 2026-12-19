#pragma once

#include <frontend/session_components/file_tracking/tracking_actions.hpp>
#include <frontend/session_components/file_tracking/tracking_items.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace FileTracking
{
    /**
     * @brief The detail pane of a local copy of a document (data-ft-detail=backup, data-ft-backup-id): its glyph, name
     *        and kind label backupKind, the actions Open (data-ft-action=open-backup, disabled unless this session
     *        reaches its server), Show Folder (show-folder) and Delete Copy (delete-backup, Danger, confirmed first),
     *        the lines of its server file, when it was kept and its size, and backupExplanation.
     */
    Nui::ElementRenderer backupDetail(TrackingActions const& actions, std::shared_ptr<BackupItem> const& item);
}
