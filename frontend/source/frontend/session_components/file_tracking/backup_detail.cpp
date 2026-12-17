#include <frontend/session_components/file_tracking/backup_detail.hpp>
#include <frontend/session_components/file_tracking/file_tracking_texts.hpp>
#include <frontend/session_components/file_tracking/status_glyph.hpp>
#include <shared_data/documents/document_backup.hpp>
#include <utility/language.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/style_variant.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <string>

namespace FileTracking
{
    namespace
    {
        Nui::ElementRenderer fact(std::string line)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            return div{class_ = "file-tracking-fact"}(text{std::move(line)}());
        }

        std::string serverOf(SharedData::DocumentBackupServer const& server)
        {
            return fmt::format("{}@{}:{}", server.user, server.host, server.port);
        }

        /**
         * @brief The server file the copy belongs to, when it was kept and its size.
         */
        Nui::ElementRenderer backupFacts(SharedData::DocumentBackup const& backup)
        {
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            const auto line = [](char const* key, std::string const& value)
            {
                return fact(fmt::format(fmt::runtime(language->get("fileTracking", key)), value));
            };
            const auto origin = fmt::format(
                fmt::runtime(language->get("fileTracking", "backupOf")), backup.path.value(), serverOf(backup.server)
            );
            // clang-format off
            return div{class_ = "file-tracking-fact-list"}(
                fact(origin),
                line("backupKeptAt", localDateTime(backup.keptAt)),
                line("orphanSize", sizeText(backup.sizeBytes))
            );
            // clang-format on
        }
    }

    Nui::ElementRenderer backupDetail(TrackingActions const& actions, std::shared_ptr<BackupItem> const& item)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        if (!item)
            return Nui::nil();

        TrackingActions const* actionsPointer = &actions;
        const auto nameText = [item]()
        {
            return Nui::observe(item->name)
                .generate(
                    [item]()
                    {
                        return item->name.value();
                    }
                );
        };
        const auto openTooltip = language->get("fileTracking", "openBackupElsewhere");

        // clang-format off
        return div{
            class_ = "file-tracking-detail",
            "data-ft-detail"_attr = "backup",
            "data-ft-backup-id"_attr = item->backupId.value(),
        }(
            header{class_ = "file-tracking-detail-header"}(
                div{class_ = "file-tracking-detail-title-row"}(
                    div{class_ = "file-tracking-detail-identity"}(
                        span{
                            class_ = "file-tracking-detail-kind-icon",
                            "aria-hidden"_attr = "true",
                        }(
                            backupGlyph()
                        ),
                        span{
                            class_ = "file-tracking-detail-name",
                            Nui::Attributes::title = nameText(),
                        }(
                            text{nameText()}()
                        ),
                        span{class_ = "file-tracking-detail-kind"}(
                            text{language->get("fileTracking", "backupKind")}()
                        )
                    ),
                    div{class_ = "file-tracking-detail-actions"}(
                        div{class_ = "file-tracking-detail-buttons"}(
                            ScriptNuiComponents::button({
                                .text = language->get("fileTracking", "openBackup"),
                                .attributes = {
                                    "data-ft-action"_attr = "open-backup",
                                    disabled = Nui::observe(item->openable).generate([item]() {
                                        return !item->openable.value();
                                    }),
                                    Nui::Attributes::title = Nui::observe(item->openable).generate(
                                        [item, openTooltip]() {
                                            return item->openable.value() ? std::string{} : openTooltip;
                                        }
                                    ),
                                    onClick = [actionsPointer, item](Nui::val)
                                    {
                                        if (actionsPointer->openBackup)
                                            actionsPointer->openBackup(item->backupId);
                                    },
                                },
                                .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
                            }),
                            ScriptNuiComponents::button({
                                .text = language->get("fileTracking", "showFolder"),
                                .attributes = {
                                    "data-ft-action"_attr = "show-folder",
                                    onClick = [actionsPointer, item](Nui::val)
                                    {
                                        if (!actionsPointer->openLocally)
                                            return;
                                        const auto folder = item->backup.value().content.parent();
                                        if (folder)
                                            actionsPointer->openLocally(*folder);
                                    },
                                },
                            }),
                            ScriptNuiComponents::button({
                                .text = language->get("fileTracking", "deleteCopy"),
                                .attributes = {
                                    "data-ft-action"_attr = "delete-backup",
                                    onClick = [actionsPointer, item](Nui::val)
                                    {
                                        if (actionsPointer->deleteBackup)
                                            actionsPointer->deleteBackup(item->backupId);
                                    },
                                },
                                .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                            })
                        )
                    )
                )
            ),
            div{class_ = "file-tracking-facts"}(
                Nui::observe(item->backup),
                [item]() -> Nui::ElementRenderer
                {
                    return backupFacts(item->backup.value());
                }
            ),
            p{class_ = "file-tracking-explanation"}(
                text{language->get("fileTracking", "backupExplanation")}()
            )
        );
        // clang-format on
    }
}
