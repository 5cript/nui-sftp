#pragma once

#include <frontend/session_components/file_tracking/tracking_actions.hpp>
#include <frontend/session_components/file_tracking/tracking_items.hpp>
#include <frontend/session_components/file_tracking/tracking_store.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace FileTracking
{
    /**
     * @brief The outliner row of a local copy of a document: a listRow (data-ft-backup-id, data-ft-name) led by
     *        backupGlyph, with when it was kept beside it and a trash button (data-ft-action=delete-backup) calling
     *        actions.deleteBackup. Selected while store.selection() holds it; activating it calls actions.select.
     */
    Nui::ElementRenderer
    backupRow(TrackingStore& store, TrackingActions const& actions, std::shared_ptr<BackupItem> const& item);
}
