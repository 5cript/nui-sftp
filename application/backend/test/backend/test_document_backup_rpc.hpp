#pragma once

#include "test_remote_documents.hpp"

#include <backend/documents/document_backup_rpc.hpp>
#include <backend/documents/document_store_rpc.hpp>

#include <nui/base64/base64.hpp>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <expected>
#include <optional>
#include <string>

namespace Test
{
    class DocumentBackupRpcTest : public RemoteDocumentsTest
    {
      protected:
        static nlohmann::json server()
        {
            return {{"protocol", "Sftp"}, {"host", "example.org"}, {"port", 22}, {"user", "deployer"}};
        }

        nlohmann::json keep(Ids::DocumentId const& id, std::string const& bytes)
        {
            return Documents::answerKeepBackup(
                *documents_,
                *backups_,
                {{"documentId", id.value()}, {"data", Nui::base64Encode(bytes)}, {"server", server()}, {"mode", "Text"}}
            );
        }

        nlohmann::json restore(std::string const& backupId)
        {
            auto answer = Documents::answerRestoreBackup(
                *documents_, *backups_, {{"backupId", backupId}, {"sessionId", sessionId_.value()}}
            );
            EXPECT_TRUE(runUntilIdle());
            return answer;
        }

        /**
         * @brief Saves through the RPC and waits until the save is on its way.
         */
        void startRpcSave(Ids::DocumentId const& id, std::string const& bytes)
        {
            answer_.reset();
            Documents::replySave(
                local_,
                *documents_,
                *backups_,
                {{"documentId", id.value()}, {"data", Nui::base64Encode(bytes)}},
                [this](nlohmann::json answer)
                {
                    answer_ = std::move(answer);
                }
            );
            EXPECT_TRUE(runUntilIdle());
        }

        nlohmann::json endRpcSave(FileTracking::UploadEnd const& ended)
        {
            endUpload(*sending().front(), ended);
            EXPECT_TRUE(runUntil(
                [this]()
                {
                    return answer_.has_value();
                }
            ));
            return answer_.value_or(nlohmann::json{});
        }

        Documents::DocumentStore local_{sizeLimit};
        std::optional<nlohmann::json> answer_{};
    };

    TEST_F(DocumentBackupRpcTest, AKeptCopyRecordsTheServerThePathAndWhatTheNextSaveExpects)
    {
        const auto id = openedId();

        const auto kept = keep(id, "echo unsaved\n");

        ASSERT_TRUE(kept.at("success").get<bool>()) << kept.dump();
        const auto listed = backups_->list();
        ASSERT_EQ(listed.size(), 1u);
        EXPECT_EQ(listed.front().path.value(), "/srv/deploy.sh");
        EXPECT_EQ(listed.front().server.host, "example.org");
        EXPECT_EQ(listed.front().mode, "Text");
        ASSERT_TRUE(listed.front().expected.has_value());
        ASSERT_TRUE(listed.front().expected->file.has_value());
        EXPECT_EQ(listed.front().expected->file->size, examined().size);
        EXPECT_EQ(listed.front().expected->file->mtime, examined().mtime);
        EXPECT_EQ(backups_->read(listed.front()), "echo unsaved\n");
    }

    TEST_F(DocumentBackupRpcTest, AnUnknownDocumentKeepsNothing)
    {
        const auto kept = keep(Ids::generateDocumentId(), "bytes");

        EXPECT_FALSE(kept.at("success").get<bool>());
        EXPECT_EQ(kept.at("failure"), "UnknownDocument");
        EXPECT_TRUE(backups_->list().empty());
    }

    TEST_F(DocumentBackupRpcTest, ARestoredBackupExpectsWhatItsDocumentExpectedAndGoesOnceSaved)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        const auto expected = examined();
        documents_->close(id);
        endSession();
        startNextSession();

        const auto restored = restore(backupId);

        ASSERT_TRUE(restored.at("success").get<bool>()) << restored.dump();
        EXPECT_EQ(Nui::base64Decode(restored.at("data").get<std::string>()), "echo unsaved\n");
        EXPECT_EQ(restored.at("path"), "/srv/deploy.sh");
        EXPECT_FALSE(restored.at("unchecked").get<bool>());
        const auto restoredId = restored.at("documentId").get<Ids::DocumentId>();
        startRpcSave(restoredId, "echo unsaved\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, expected);
        const auto saved = endRpcSave(
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 300u, .size = 13u}}
        );
        EXPECT_TRUE(saved.at("success").get<bool>());
        EXPECT_TRUE(backups_->list().empty());
    }

    TEST_F(DocumentBackupRpcTest, ARestoredBackupWhoseSaveConflictsStays)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        const auto restoredId = restore(backupId).at("documentId").get<Ids::DocumentId>();

        startRpcSave(restoredId, "echo unsaved\n");
        const auto conflict =
            endRpcSave({.reason = SharedData::OperationCompletionReason::Failed, .changedOnServer = true});

        EXPECT_EQ(conflict.at("failure"), "Conflict");
        EXPECT_EQ(backups_->list().size(), 1u);
    }

    TEST_F(DocumentBackupRpcTest, ARestoredBackupGoesWhenItsDocumentTakesTheServersTextByReload)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        const auto restoredId = restore(backupId).at("documentId").get<Ids::DocumentId>();
        startRpcSave(restoredId, "echo unsaved\n");
        ASSERT_EQ(
            endRpcSave({.reason = SharedData::OperationCompletionReason::Failed, .changedOnServer = true})
                .at("failure"),
            "Conflict"
        );
        fileSystem_->addFile(remote("/srv/deploy.sh"), "echo theirs\n");
        std::optional<std::expected<Documents::ReloadedDocument, Documents::OpenError>> reloaded;
        documents_->reload(
            restoredId,
            [&reloaded](auto result)
            {
                reloaded = std::move(result);
            }
        );
        ASSERT_TRUE(runUntil(
            [&reloaded]()
            {
                return reloaded.has_value();
            }
        ));
        ASSERT_TRUE(reloaded->has_value());

        const auto refused = Documents::answerAdoptReload(
            local_, *documents_, *backups_, {{"documentId", restoredId.value()}, {"revision", "unknown"}}
        );
        EXPECT_FALSE(refused.at("success").get<bool>());
        EXPECT_EQ(backups_->list().size(), 1u) << "a refused reload keeps the copy";
        const auto adopted = Documents::answerAdoptReload(
            local_, *documents_, *backups_, {{"documentId", restoredId.value()}, {"revision", (*reloaded)->revision}}
        );

        EXPECT_TRUE(adopted.at("success").get<bool>());
        EXPECT_TRUE(backups_->list().empty());
    }

    TEST_F(DocumentBackupRpcTest, ABackupIsRestoredOnlyOnceAtATime)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        ASSERT_TRUE(restore(backupId).at("success").get<bool>());

        const auto again = restore(backupId);

        EXPECT_FALSE(again.at("success").get<bool>());
        EXPECT_EQ(again.at("failure"), "Overlaps");
    }

    TEST_F(DocumentBackupRpcTest, ARestoreWithoutItsSessionOrItsBackupIsRefused)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        documents_->close(id);

        EXPECT_EQ(restore(Ids::generateDocumentBackupId().value()).at("failure"), "NotFound");
        connected_ = false;
        EXPECT_EQ(restore(backupId).at("failure"), "NotConnected");
        EXPECT_EQ(backups_->list().size(), 1u);
    }

    TEST_F(DocumentBackupRpcTest, KeepingARestoredDocumentAgainReplacesItsBackup)
    {
        const auto id = openedId();
        const auto first = keep(id, "echo first\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        const auto restoredId = restore(first).at("documentId").get<Ids::DocumentId>();

        const auto second = keep(restoredId, "echo second\n");

        ASSERT_TRUE(second.at("success").get<bool>());
        const auto listed = backups_->list();
        ASSERT_EQ(listed.size(), 1u);
        EXPECT_EQ(listed.front().id.value(), second.at("backup").at("id").get<std::string>());
        EXPECT_EQ(backups_->read(listed.front()), "echo second\n");
    }

    TEST_F(DocumentBackupRpcTest, ARemovedBackupIsNotRemovedAgainByTheSaveOfItsDocument)
    {
        const auto id = openedId();
        const auto backupId = keep(id, "echo unsaved\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        const auto restoredId = restore(backupId).at("documentId").get<Ids::DocumentId>();

        const auto removed = Documents::answerRemoveBackup(*documents_, *backups_, {{"backupId", backupId}});
        ASSERT_TRUE(removed.at("success").get<bool>());
        EXPECT_TRUE(Documents::answerListBackups(*backups_).at("backups").empty());

        EXPECT_FALSE(documents_->saveTargetOf(restoredId)->backup.has_value());
    }

    TEST_F(DocumentBackupRpcTest, ACopyKeptWhileASaveGoesStaysWhenThatSaveEnds)
    {
        const auto id = openedId();
        const auto first = keep(id, "echo first\n").at("backup").at("id").get<std::string>();
        documents_->close(id);
        const auto restoredId = restore(first).at("documentId").get<Ids::DocumentId>();
        startRpcSave(restoredId, "echo first\n");

        const auto second = keep(restoredId, "echo newer\n").at("backup").at("id").get<std::string>();
        const auto saved = endRpcSave(
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 300u, .size = 11u}}
        );

        EXPECT_TRUE(saved.at("success").get<bool>());
        const auto listed = backups_->list();
        ASSERT_EQ(listed.size(), 1u);
        EXPECT_EQ(listed.front().id.value(), second);
    }
}
