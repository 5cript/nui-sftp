#include <backend/documents/document_backup_rpc.hpp>
#include <log/log.hpp>
#include <utility/enum_string_convert.hpp>
#include <utility/error_message.hpp>

#include <nui/base64/base64.hpp>

#include <string>

namespace Documents
{
    namespace
    {
        using SharedData::DocumentOpenFailure;
        using SharedData::DocumentSaveFailure;

        template <typename FailureT>
        nlohmann::json failed(FailureT failure, std::string const& message)
        {
            const auto name = Utility::enumToString(failure);
            return {{"success", false}, {"failure", name}, {"error", message.empty() ? name : message}};
        }

        SharedData::DocumentBackupExpectation expectationOf(FileTracking::ExpectedDestination const& expected)
        {
            SharedData::DocumentBackupExpectation expectation{.recreateWhenGone = expected.recreateWhenGone};
            if (expected.file)
                expectation.file = SharedData::DocumentBackupServerFile{
                    .mtime = expected.file->mtime,
                    .size = expected.file->size,
                    .mtimePrecision = expected.file->mtimePrecision,
                };
            return expectation;
        }

        FileTracking::ExpectedDestination expectedOf(SharedData::DocumentBackupExpectation const& expectation)
        {
            FileTracking::ExpectedDestination expected{.recreateWhenGone = expectation.recreateWhenGone};
            if (expectation.file)
                expected.file = FileTracking::ServerState{
                    .mtime = expectation.file->mtime,
                    .size = expectation.file->size,
                    .mtimePrecision = expectation.file->mtimePrecision,
                };
            return expected;
        }

        void removeOld(DocumentBackups& backups, Ids::DocumentBackupId const& backup)
        {
            if (const auto removed = backups.remove(backup); !removed)
                Log::warn(
                    "DocumentBackups: the backup {} stays, removing it failed: {}",
                    backup.value(),
                    Utility::errorMessage(removed.error())
                );
        }
    }

    nlohmann::json answerKeepBackup(RemoteDocuments& remote, DocumentBackups& backups, nlohmann::json const& parameters)
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        const auto target = remote.saveTargetOf(id);
        if (!target)
            return failed(DocumentSaveFailure::UnknownDocument, {});
        const DocumentBackups::Facts facts{
            .server = parameters.at("server").get<SharedData::DocumentBackupServer>(),
            .path = target->path,
            .mode = parameters.at("mode").get<std::string>(),
            .expected = target->expected ? std::optional{expectationOf(*target->expected)} : std::nullopt,
        };
        const auto kept = backups.keep(facts, Nui::base64Decode(parameters.at("data").get<std::string>()));
        if (!kept)
            return failed(DocumentSaveFailure::WriteFailed, Utility::errorMessage(kept.error()));
        Log::info("DocumentBackups: kept {} of '{}' as {}", id.value(), target->path.value(), kept->id.value());
        if (target->backup)
            removeOld(backups, *target->backup);
        remote.replaceBackup(id, kept->id);
        return {{"success", true}, {"backup", *kept}};
    }

    nlohmann::json answerListBackups(DocumentBackups const& backups)
    {
        return {{"success", true}, {"backups", backups.list()}};
    }

    nlohmann::json
    answerRemoveBackup(RemoteDocuments& remote, DocumentBackups& backups, nlohmann::json const& parameters)
    {
        const auto backup = parameters.at("backupId").get<Ids::DocumentBackupId>();
        if (const auto removed = backups.remove(backup); !removed)
            return {{"success", false}, {"error", Utility::errorMessage(removed.error())}};
        remote.forgetBackup(backup);
        Log::info("DocumentBackups: removed {}", backup.value());
        return {{"success", true}};
    }

    nlohmann::json
    answerRestoreBackup(RemoteDocuments& remote, DocumentBackups const& backups, nlohmann::json const& parameters)
    {
        const auto found = backups.find(parameters.at("backupId").get<Ids::DocumentBackupId>());
        if (!found)
            return failed(DocumentOpenFailure::NotFound, {});
        const auto bytes = backups.read(*found);
        if (!bytes)
            return failed(DocumentOpenFailure::ReadFailed, Utility::errorMessage(bytes.error()));
        const auto adopted = remote.adoptBackup(
            Ids::makeSessionId(parameters.at("sessionId").get<std::string>()),
            found->path,
            found->expected ? std::optional{expectedOf(*found->expected)} : std::nullopt,
            found->id
        );
        if (!adopted)
            return failed(adopted.error().failure, adopted.error().message);
        return {
            {"success", true},
            {"documentId", *adopted},
            {"data", Nui::base64Encode(*bytes)},
            {"readOnly", nullptr},
            {"path", found->path.value()},
            {"unchecked", !found->expected.has_value()},
            {"backup", *found},
        };
    }

    void removeSavedBackup(
        RemoteDocuments& remote,
        DocumentBackups& backups,
        Ids::DocumentId const& id,
        Ids::DocumentBackupId const& backup
    )
    {
        const auto target = remote.saveTargetOf(id);
        if (target && target->backup != backup)
            return;
        removeOld(backups, backup);
        remote.forgetBackup(backup);
        Log::info("DocumentBackups: {} matches its server, its backup {} went", id.value(), backup.value());
    }
}
