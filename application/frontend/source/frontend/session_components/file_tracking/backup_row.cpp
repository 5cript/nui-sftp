#include <frontend/session_components/file_tracking/backup_row.hpp>
#include <frontend/session_components/file_tracking/status_glyph.hpp>
#include <utility/language.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/list_row.hpp>
#include <script-nui-components/style_variant.hpp>

#include <ui5-sap-icons/icons/delete.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <string>
#include <variant>

namespace FileTracking
{
    namespace
    {
        bool holdsBackup(Selection const& selection, Ids::DocumentBackupId const& backupId)
        {
            auto const* selected = std::get_if<Ids::DocumentBackupId>(&selection);
            return selected != nullptr && *selected == backupId;
        }

        Nui::ElementRenderer trashButton(TrackingActions const& actions, std::shared_ptr<BackupItem> const& item)
        {
            using namespace Nui::Attributes;
            namespace Snc = ScriptNuiComponents;

            const auto deleteFormat = language->get("fileTracking", "deleteBackupTooltip");

            // clang-format off
            const auto tooltip = Nui::observe(item->name).generate([item, deleteFormat]() {
                return fmt::format(fmt::runtime(deleteFormat), item->name.value());
            });
            return Snc::button({
                .icon = Ui5Icons::delete_(),
                .attributes = {
                    "data-class"_attr = "file-tracking-trash",
                    "data-ft-action"_attr = "delete-backup",
                    type = "button",
                    title = tooltip,
                    "aria-label"_attr = tooltip,
                    onClick = [&actions, item]() {
                        actions.deleteBackup(item->backupId);
                    },
                },
                .styleVariant = Snc::StyleVariant::Transparent,
            });
            // clang-format on
        }
    }

    Nui::ElementRenderer
    backupRow(TrackingStore& store, TrackingActions const& actions, std::shared_ptr<BackupItem> const& item)
    {
        using namespace Nui::Attributes;
        namespace Snc = ScriptNuiComponents;

        // clang-format off
        return Snc::listRow({
            .leading = backupGlyph(),
            .label = item->name,
            .sideText = item->sideText,
            .trailing = trashButton(actions, item),
            .selected = Nui::observe(store.selection()).generate([&store, item]() {
                return holdsBackup(store.selection().value(), item->backupId);
            }),
            .onActivate = [&actions, item]() {
                actions.select(Selection{item->backupId});
            },
            .attributes = {
                "data-ft-backup-id"_attr = item->backupId.value(),
                "data-ft-name"_attr = item->name,
                title = item->name,
            },
        });
        // clang-format on
    }
}
