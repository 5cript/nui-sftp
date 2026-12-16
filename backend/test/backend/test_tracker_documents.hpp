#pragma once

#include "test_tracker.hpp"

#include <utility/localized_message.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace Test
{
    /**
     * @brief Documents of the editor whose saves go to the server through the tracker.
     */
    class TrackerDocumentTest : public TrackerTest
    {
      protected:
        const FileTracking::ServerState read_{.mtime = 100u, .size = 9u};
        Ids::DocumentId documentId_{Ids::generateDocumentId()};
        std::vector<FileTracking::DocumentSave> saves_{};
        std::vector<FileTracking::DocumentSaveProgress> progress_{};

        void SetUp() override
        {
            TrackerTest::SetUp();
            remote_->server["/srv/deploy.sh"] = read_;
        }

        std::expected<void, std::string> registerDocument(
            std::string const& remotePath = "/srv/deploy.sh",
            std::optional<Ids::DocumentId> const& documentId = std::nullopt
        )
        {
            return tracker_->registerDocument(
                documentId.value_or(documentId_),
                remote(remotePath),
                FileTracking::ExpectedDestination{.file = serverStateAt(remotePath)},
                [this](FileTracking::DocumentSave const& save)
                {
                    saves_.push_back(save);
                },
                [this](FileTracking::DocumentSaveProgress const& progress)
                {
                    progress_.push_back(progress);
                }
            );
        }

        /**
         * @brief The upload @p upload tells it sent @p bytesSent of @p bytesTotal.
         */
        void progressOf(FakeRemote::Queued const& upload, std::uint64_t bytesSent, std::uint64_t bytesTotal)
        {
            ASSERT_TRUE(upload.onUploadProgress);
            upload.onUploadProgress({.bytesSent = bytesSent, .bytesTotal = bytesTotal});
        }

        std::vector<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> progressTold() const
        {
            std::vector<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> told;
            for (auto const& progress : progress_)
                told.emplace_back(progress.save, progress.bytesSent, progress.bytesTotal);
            return told;
        }

        std::uint64_t
        save(std::string content, FileTracking::DocumentSaveCheck check = FileTracking::DocumentSaveCheck::Unchanged)
        {
            const auto saved =
                tracker_->saveDocument(documentId_, std::make_shared<std::string const>(std::move(content)), check);
            EXPECT_TRUE(saved.has_value());
            EXPECT_TRUE(runUntilIdle());
            return saved.value_or(0u);
        }

        /**
         * @brief The uploads of documents not ended yet.
         */
        std::vector<FakeRemote::Queued*> sending()
        {
            std::vector<FakeRemote::Queued*> found;
            for (auto* upload : remote_->of("upload"))
                if (!upload->ended && std::holds_alternative<FileTracking::UploadContent>(upload->upload.source))
                    found.push_back(upload);
            return found;
        }

        /**
         * @brief Ends @p upload as @p ended tells, the server has what it tells then.
         */
        void endUpload(FakeRemote::Queued& upload, FileTracking::UploadEnd const& ended)
        {
            if (ended.destinationState)
                remote_->server[upload.destination] = *ended.destinationState;
            endAs(upload, ended);
            ASSERT_TRUE(runUntilIdle());
        }

        SharedData::TrackedEntry const* shownDocument() const
        {
            for (auto const& entry : std::views::values(view_->entries))
                if (entry.documentId == documentId_)
                    return &entry;
            return nullptr;
        }

        /**
         * @brief A watch uploads to /srv/deploy.sh and is stopped: its upload holds the path until it ended, while the
         *        path is free for a document.
         */
        FakeRemote::Queued* stoppedWatchUploading()
        {
            write(root_ / "local" / "notes.txt", "watched\n");
            EXPECT_TRUE(
                tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh")).has_value()
            );
            EXPECT_TRUE(runUntilIdle());
            auto* upload = lastUploadTo("/srv/deploy.sh");
            tracker_->stop(onlyEntry().watchId);
            EXPECT_TRUE(runUntilIdle());
            return upload;
        }

        /**
         * @brief Ends the upload on its way as changed on the server, which has @p theirs then.
         */
        void conflictWith(std::optional<FileTracking::ServerState> theirs)
        {
            if (!theirs)
                remote_->server.erase("/srv/deploy.sh");
            endUpload(
                *sending().front(),
                {.reason = SharedData::OperationCompletionReason::Failed,
                    .changedOnServer = true,
                    .destinationState = theirs}
            );
        }

        std::vector<std::pair<std::uint64_t, FileTracking::DocumentSaveOutcome>> outcomes() const
        {
            std::vector<std::pair<std::uint64_t, FileTracking::DocumentSaveOutcome>> told;
            for (auto const& save : saves_)
                told.emplace_back(save.save, save.outcome);
            return told;
        }
    };

    using Outcome = FileTracking::DocumentSaveOutcome;
    using Check = FileTracking::DocumentSaveCheck;

    TEST_F(TrackerDocumentTest, ADocumentIsShownAndItsSaveReplacesWhatTheServerHad)
    {
        ASSERT_TRUE(registerDocument().has_value());
        const auto* shown = shownDocument();
        ASSERT_NE(shown, nullptr);
        EXPECT_EQ(shown->name, "deploy.sh");
        EXPECT_EQ(shown->remotePath, remote("/srv/deploy.sh"));
        EXPECT_FALSE(shown->uploading);

        EXPECT_EQ(save("echo new\n"), 1u);

        ASSERT_EQ(sending().size(), 1u);
        auto& upload = *sending().front();
        EXPECT_EQ(upload.source, "echo new\n");
        EXPECT_EQ(upload.destination, "/srv/deploy.sh");
        ASSERT_TRUE(upload.upload.expectedDestination.has_value());
        EXPECT_EQ(upload.upload.expectedDestination->file, read_);
        EXPECT_TRUE(shownDocument()->uploading);

        const FileTracking::ServerState saved{.mtime = 200u, .size = 9u};
        endUpload(upload, {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved});

        ASSERT_EQ(saves_.size(), 1u);
        EXPECT_EQ(saves_.front().save, 1u);
        EXPECT_EQ(saves_.front().outcome, Outcome::Saved);
        EXPECT_EQ(saves_.front().serverState, saved);
        EXPECT_FALSE(shownDocument()->uploading);

        EXPECT_EQ(save("echo newer\n"), 2u);
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(TrackerDocumentTest, AFileChangedOnTheServerIsAConflictTheViewDoesNotListAndAnOverwriteReplacesIt)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("echo mine\n");
        const FileTracking::ServerState theirs{.mtime = 300u, .size = 20u};

        conflictWith(theirs);

        EXPECT_TRUE(view_->conflicts.empty());
        ASSERT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Conflict}}));
        EXPECT_EQ(saves_.back().serverState, theirs);
        EXPECT_FALSE(shownDocument()->uploading);

        EXPECT_EQ(save("echo mine, edited\n", Check::Overwrite), 2u);

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "echo mine, edited\n");
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
        const FileTracking::ServerState replaced{.mtime = 400u, .size = 10u};
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = replaced}
        );
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Conflict}, {2u, Outcome::Saved}}));
        save("echo again\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, replaced);
    }

    TEST_F(TrackerDocumentTest, ASaveWritesTheFileAgainWhenTheServerLostIt)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("echo mine\n");

        ASSERT_EQ(sending().size(), 1u);
        const auto compared = FileTracking::comparedStateOf(sending().front()->upload.expectedDestination);
        ASSERT_TRUE(compared.has_value());
        EXPECT_TRUE(compared->exists);
        EXPECT_FALSE(compared->mustStillExist);
    }

    TEST_F(TrackerDocumentTest, AConflictWithoutAStateLeavesTheNextSaveExpectingWhatWasRead)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("echo mine\n");

        conflictWith(std::nullopt);

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Conflict}}));
        EXPECT_FALSE(saves_.back().serverState.has_value());
        save("echo again\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
    }

    TEST_F(TrackerDocumentTest, WhatTheEditorReadAgainIsWhatTheNextSaveExpects)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("echo mine\n");
        const FileTracking::ServerState theirs{.mtime = 300u, .size = 20u};
        conflictWith(theirs);

        tracker_->expectDocument(documentId_, FileTracking::ExpectedDestination{.file = theirs});
        save("echo reloaded and changed\n");

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, theirs);
    }

    TEST_F(TrackerDocumentTest, ASaveWhileTheLastIsOnItsWayStopsItAndGoesOnceItEnded)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        ASSERT_EQ(sending().size(), 1u);
        auto* first = sending().front();

        EXPECT_EQ(save("second\n"), 2u);
        EXPECT_EQ(save("third\n"), 3u);

        // Stopped while it uploads, by its own operation: the second never starts, the third took its place.
        ASSERT_TRUE(first->upload.operationId.has_value());
        EXPECT_EQ(remote_->cancelledOperations, std::vector{*first->upload.operationId});
        EXPECT_TRUE(remote_->cancels.empty());
        EXPECT_EQ(sending().size(), 1u);
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{2u, Outcome::Stopped}}));

        endUpload(*first, {.reason = SharedData::OperationCompletionReason::Canceled});

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{2u, Outcome::Stopped}, {1u, Outcome::Stopped}}));
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "third\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
        EXPECT_TRUE(shownDocument()->uploading);
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 500u, .size = 6u}}
        );
        EXPECT_EQ(
            outcomes(), (decltype(outcomes()){{2u, Outcome::Stopped}, {1u, Outcome::Stopped}, {3u, Outcome::Saved}})
        );
        EXPECT_FALSE(shownDocument()->uploading);
    }

    TEST_F(TrackerDocumentTest, TheDocumentHearsHowFarTheUploadOfTheSaveOnItsWayIs)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        auto* first = sending().front();
        progressOf(*first, 2u, 6u);
        EXPECT_EQ(save("second\n"), 2u);

        // Stopped, the first is the one on its way until its upload ended.
        progressOf(*first, 4u, 6u);
        auto lateProgress = first->onUploadProgress;
        endUpload(*first, {.reason = SharedData::OperationCompletionReason::Canceled});
        auto* second = sending().front();
        // A progress of the first that comes after its end is not the second's.
        lateProgress({.bytesSent = 6u, .bytesTotal = 6u});
        progressOf(*second, 7u, 7u);

        EXPECT_EQ(progressTold(), (decltype(progressTold()){{1u, 2u, 6u}, {1u, 4u, 6u}, {2u, 7u, 7u}}));
    }

    TEST_F(TrackerDocumentTest, AStoppedSaveThatReplacedTheFileAnywayIsWhatTheNextSaveExpects)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        auto* first = sending().front();
        save("second\n");

        // The stop came after the server's file was replaced.
        const FileTracking::ServerState saved{.mtime = 200u, .size = 6u};
        endUpload(*first, {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved});

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Saved}}));
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "second\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(TrackerDocumentTest, AFailedSaveTellsWhy)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");

        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::UploadFailureInfo{
                    .reason = SharedData::UploadFailureReason::PermissionDeniedOnServer,
                    .detail = "Permission denied",
                }}
        );

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Failed}}));
        ASSERT_TRUE(saves_.back().failure.has_value());
        EXPECT_EQ(saves_.back().failure->reason, SharedData::UploadFailureReason::PermissionDeniedOnServer);
        EXPECT_TRUE(view_->failures.empty());
        EXPECT_FALSE(shownDocument()->uploading);
    }

    TEST_F(TrackerDocumentTest, ADocumentAndAWatchOverlappingOnTheServerAreRefusedBothWays)
    {
        ASSERT_TRUE(tracker_->uploadAndWatch(local(root_ / "local" / "project"), remote("/srv/project")).has_value());
        const auto belowWatch = registerDocument("/srv/project/src/main.cpp");
        ASSERT_FALSE(belowWatch.has_value());
        EXPECT_EQ(Utility::parseLocalizedMessage(belowWatch.error()).key, "backend.fileTracking.documentOverlapsWatch");

        ASSERT_TRUE(registerDocument().has_value());
        const auto watchOntoDocument =
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh"));
        ASSERT_FALSE(watchOntoDocument.has_value());
        EXPECT_EQ(
            Utility::parseLocalizedMessage(watchOntoDocument.error()).key, "backend.fileTracking.remoteOverlapsDocument"
        );
        const auto secondDocument = registerDocument("/srv/deploy.sh", Ids::generateDocumentId());
        ASSERT_FALSE(secondDocument.has_value());
        EXPECT_EQ(
            Utility::parseLocalizedMessage(secondDocument.error()).key, "backend.fileTracking.documentOverlapsDocument"
        );
        EXPECT_FALSE(registerDocument("/srv/other.sh").has_value()) << "the same document twice";
    }

    TEST_F(TrackerDocumentTest, AnUnregisteredDocumentLeavesTheViewAndHearsNothingOfItsLastSave)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        ASSERT_EQ(sending().size(), 1u);
        const auto watchId = shownDocument()->watchId;
        saves_.clear();

        tracker_->unregisterDocument(documentId_);

        EXPECT_EQ(shownDocument(), nullptr);
        EXPECT_EQ(view_->removed.back(), watchId.value());
        EXPECT_FALSE(tracker_->saveDocument(documentId_, std::make_shared<std::string const>("x")).has_value());
        endUpload(*sending().front(), {.reason = SharedData::OperationCompletionReason::Completed});
        EXPECT_TRUE(saves_.empty());
        // Its server path is free for a watch again.
        EXPECT_TRUE(
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh")).has_value()
        );
    }

    TEST_F(TrackerDocumentTest, ALostConnectionStopsEverySaveAndTakesTheDocumentOffTheView)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        save("second\n");

        tracker_->connectionLost();
        ASSERT_TRUE(runUntilIdle());

        EXPECT_EQ(shownDocument(), nullptr);
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Stopped}, {2u, Outcome::Stopped}}));
        EXPECT_FALSE(tracker_->saveDocument(documentId_, std::make_shared<std::string const>("x")).has_value());
    }

    TEST_F(TrackerDocumentTest, ShutDownStopsEverySaveAndTheUploadOnItsWay)
    {
        const auto other = Ids::generateDocumentId();
        remote_->server["/srv/other.sh"] = read_;
        ASSERT_TRUE(registerDocument().has_value());
        ASSERT_TRUE(registerDocument("/srv/other.sh", other).has_value());
        ASSERT_TRUE(tracker_->saveDocument(other, std::make_shared<std::string const>("conflicting\n")).has_value());
        ASSERT_TRUE(runUntilIdle());
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Failed,
                .changedOnServer = true,
                .destinationState = FileTracking::ServerState{.mtime = 300u, .size = 20u}}
        );
        save("first\n");
        const auto first = sending().front()->upload.operationId;
        save("second\n");
        remote_->cancelledOperations.clear();

        tracker_->shutDown();
        ASSERT_TRUE(runUntilIdle());

        EXPECT_EQ(saves_.size(), 3u);
        EXPECT_EQ(std::ranges::count(outcomes() | std::views::values, Outcome::Stopped), 2);
        ASSERT_TRUE(first.has_value());
        EXPECT_EQ(remote_->cancelledOperations, std::vector{*first});
    }

    TEST_F(TrackerDocumentTest, ADocumentRegisteredAgainAfterItsLastSaveHearsOnlyOfItsOwnSaves)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("before closing\n");
        tracker_->unregisterDocument(documentId_);
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 200u, .size = 15u}}
        );
        ASSERT_TRUE(registerDocument().has_value());

        save("after opening again\n");

        EXPECT_TRUE(saves_.empty());
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "after opening again\n");
        const FileTracking::ServerState saved{.mtime = 300u, .size = 20u};
        endUpload(
            *sending().front(), {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved}
        );
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Saved}}));
    }

    TEST_F(TrackerDocumentTest, AnOverwriteStoppedByAnotherSaveLeavesItToOverwrite)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("mine\n", Check::Overwrite);
        auto* overwriting = sending().front();

        save("mine, edited\n");
        endUpload(*overwriting, {.reason = SharedData::OperationCompletionReason::Canceled});

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "mine, edited\n");
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
    }

    TEST_F(TrackerDocumentTest, AStoppedSaveThatFailedIsToldStopped)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        auto* first = sending().front();
        save("second\n");

        endUpload(
            *first,
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::UploadFailureInfo{.reason = SharedData::UploadFailureReason::Unknown}}
        );

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Stopped}}));
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "second\n");
    }

    TEST_F(TrackerDocumentTest, ASaveWhoseServerStateIsUnknownLeavesTheNextExpectingWhatWasRead)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");

        endUpload(*sending().front(), {.reason = SharedData::OperationCompletionReason::Completed});
        save("second\n");

        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Saved}}));
        EXPECT_FALSE(saves_.front().serverState.has_value());
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
    }

    TEST_F(TrackerDocumentTest, AnUnregisteredDocumentStillSendsItsLastSaveAndIsForgottenOnceItEnded)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("first\n");
        auto* first = sending().front();
        save("second\n");
        saves_.clear();

        tracker_->unregisterDocument(documentId_);
        endUpload(*first, {.reason = SharedData::OperationCompletionReason::Canceled});

        // The save waiting behind the stopped one is the user's last word.
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "second\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
        EXPECT_EQ(shownDocument(), nullptr);
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 200u, .size = 7u}}
        );
        EXPECT_TRUE(saves_.empty());
        EXPECT_TRUE(sending().empty());
        EXPECT_EQ(shownDocument(), nullptr);

        // Forgotten: nothing of it is left to stop.
        remote_->cancelledOperations.clear();
        tracker_->shutDown();
        ASSERT_TRUE(runUntilIdle());
        EXPECT_TRUE(remote_->cancelledOperations.empty());
    }

    TEST_F(TrackerDocumentTest, AnUnregisteredDocumentsSaveWaitingForItsTurnStillGoes)
    {
        auto* watchUpload = stoppedWatchUploading();
        ASSERT_NE(watchUpload, nullptr);
        ASSERT_TRUE(registerDocument().has_value());
        save("last\n");
        EXPECT_TRUE(sending().empty());

        tracker_->unregisterDocument(documentId_);
        EXPECT_TRUE(tracker_->isSavingTo(remote("/srv/deploy.sh")));
        endUpload(
            *watchUpload,
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 150u, .size = 8u}}
        );

        // It expects what it read: the watch's upload that landed meanwhile is a change it never showed.
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "last\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
        endUpload(*sending().front(), {.reason = SharedData::OperationCompletionReason::Completed});
        EXPECT_TRUE(saves_.empty());
        EXPECT_FALSE(tracker_->isSavingTo(remote("/srv/deploy.sh")));
    }

    TEST_F(TrackerDocumentTest, AnUnregisteredDocumentsLastSaveMeetingAChangeIsDroppedUnlisted)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("mine\n");
        saves_.clear();

        tracker_->unregisterDocument(documentId_);
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Failed,
                .changedOnServer = true,
                .destinationState = FileTracking::ServerState{.mtime = 300u, .size = 20u}}
        );

        EXPECT_TRUE(view_->conflicts.empty());
        EXPECT_TRUE(saves_.empty());
        EXPECT_TRUE(sending().empty());
    }

    TEST_F(TrackerDocumentTest, ShutDownStopsTheLastSaveOfAnUnregisteredDocument)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("mine\n");
        const auto operationId = sending().front()->upload.operationId;
        tracker_->unregisterDocument(documentId_);

        tracker_->shutDown();
        ASSERT_TRUE(runUntilIdle());

        ASSERT_TRUE(operationId.has_value());
        EXPECT_EQ(remote_->cancelledOperations, std::vector{*operationId});
    }

    TEST_F(TrackerDocumentTest, AnOverwriteOfAFileDeletedOnTheServerCreatesItAgain)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("mine\n");
        conflictWith(std::nullopt);

        save("mine\n", Check::Overwrite);

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
        const FileTracking::ServerState created{.mtime = 400u, .size = 5u};
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = created}
        );
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Conflict}, {2u, Outcome::Saved}}));
    }

    TEST_F(TrackerDocumentTest, ADocumentWithoutAKnownStateSavesWithoutChecks)
    {
        ASSERT_TRUE(tracker_
                ->registerDocument(
                    documentId_,
                    remote("/srv/deploy.sh"),
                    std::nullopt,
                    [this](FileTracking::DocumentSave const& save)
                    {
                        saves_.push_back(save);
                    }
                )
                .has_value());
        tracker_->expectDocument(documentId_, FileTracking::ExpectedDestination{.file = read_});

        save("first\n");
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 200u, .size = 6u}}
        );
        save("second\n");
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
    }

    TEST_F(TrackerDocumentTest, AFileWhoseClosedDocumentIsStillSavingIsRefusedUntilTheSaveEnded)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("last\n");
        tracker_->unregisterDocument(documentId_);
        bool saved = false;
        tracker_->whenSavedTo(
            remote("/srv/deploy.sh"),
            [&saved]()
            {
                saved = true;
            }
        );
        ASSERT_TRUE(runUntilIdle());

        EXPECT_TRUE(tracker_->isSavingTo(remote("/srv/deploy.sh")));
        EXPECT_FALSE(tracker_->isSavingTo(remote("/srv/other.sh")));
        const auto refused = registerDocument("/srv/deploy.sh", Ids::generateDocumentId());
        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error(), Utility::localizedMessage("backend.fileTracking.stillSaving", "/srv/deploy.sh"));
        EXPECT_FALSE(saved);

        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Completed,
                .destinationState = FileTracking::ServerState{.mtime = 200u, .size = 5u}}
        );

        EXPECT_TRUE(saved);
        EXPECT_FALSE(tracker_->isSavingTo(remote("/srv/deploy.sh")));
        EXPECT_TRUE(registerDocument("/srv/deploy.sh", Ids::generateDocumentId()).has_value());
    }

    TEST_F(TrackerDocumentTest, AWaiterForAClosedDocumentsSaveHearsOfShutDown)
    {
        ASSERT_TRUE(registerDocument().has_value());
        save("last\n");
        tracker_->unregisterDocument(documentId_);
        bool saved = false;
        tracker_->whenSavedTo(
            remote("/srv/deploy.sh"),
            [&saved]()
            {
                saved = true;
            }
        );

        tracker_->shutDown();
        ASSERT_TRUE(runUntilIdle());

        EXPECT_TRUE(saved);
    }

    TEST_F(TrackerDocumentTest, StopAllLeavesDocumentsTheirSavesAndTheirLastSaves)
    {
        const auto closed = Ids::generateDocumentId();
        remote_->server["/srv/closed.sh"] = read_;
        ASSERT_TRUE(registerDocument().has_value());
        ASSERT_TRUE(registerDocument("/srv/closed.sh", closed).has_value());
        ASSERT_TRUE(tracker_->saveDocument(closed, std::make_shared<std::string const>("last\n")).has_value());
        tracker_->unregisterDocument(closed);
        save("first\n");
        save("second\n");
        remote_->cancelledOperations.clear();
        saves_.clear();

        tracker_->stopAll();
        ASSERT_TRUE(runUntilIdle());

        EXPECT_TRUE(saves_.empty());
        EXPECT_TRUE(remote_->cancelledOperations.empty());
        EXPECT_NE(shownDocument(), nullptr);
        EXPECT_TRUE(tracker_->isSavingTo(remote("/srv/closed.sh")));
        EXPECT_FALSE(registerDocument("/srv/deploy.sh", Ids::generateDocumentId()).has_value()) << "still claimed";
    }

    TEST_F(TrackerDocumentTest, ASaveWaitingForItsTurnKeepsItThroughStopAll)
    {
        auto* watchUpload = stoppedWatchUploading();
        ASSERT_NE(watchUpload, nullptr);
        ASSERT_TRUE(registerDocument().has_value());
        save("waiting\n");
        ASSERT_TRUE(sending().empty());

        tracker_->stopAll();
        ASSERT_TRUE(runUntilIdle());
        endUpload(*watchUpload, {.reason = SharedData::OperationCompletionReason::Completed});

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "waiting\n");
    }

    TEST_F(TrackerDocumentTest, WatchesAboveADocumentAndOpenedCopiesOfItAreRefused)
    {
        ASSERT_TRUE(registerDocument().has_value());

        const auto above = tracker_->uploadAndWatch(local(root_ / "local" / "project"), remote("/srv"));
        const auto opened = open("/srv/deploy.sh", /*watch=*/true);

        ASSERT_FALSE(above.has_value());
        EXPECT_EQ(Utility::parseLocalizedMessage(above.error()).key, "backend.fileTracking.remoteOverlapsDocument");
        ASSERT_FALSE(opened.has_value());
        ASSERT_TRUE(opened.error().has_value());
        EXPECT_EQ(Utility::parseLocalizedMessage(*opened.error()).key, "backend.fileTracking.remoteOverlapsDocument");
        EXPECT_TRUE(remote_->of("download").empty());
    }

    TEST_F(TrackerDocumentTest, AWatchedFileRenamedOntoADocumentsServerPathStopsAsOverlapping)
    {
        const auto watched = root_ / "local" / "b" / "g.txt";
        const auto moved = root_ / "local" / "b" / "deploy.sh";
        std::filesystem::create_directories(watched.parent_path());
        write(watched, "watched");
        remote_->server.erase("/srv/deploy.sh");
        remote_->server["/srv/R5/deploy.sh"] = read_;
        ASSERT_TRUE(registerDocument("/srv/R5/deploy.sh").has_value());
        ASSERT_TRUE(tracker_->uploadAndWatch(local(watched), remote("/srv/R5/g.txt")).has_value());
        completeEverything();
        const auto watchId = watchIdNamed("g.txt");
        ASSERT_NO_FATAL_FAILURE(flushWatches());

        std::filesystem::rename(watched, moved);

        ASSERT_TRUE(runUntil(
            [this, &watchId]()
            {
                return stopOf(watchId).has_value();
            },
            std::chrono::seconds{10}
        ));
        const auto stop = *stopOf(watchId);
        EXPECT_EQ(stop.reason, SharedData::WatchStopReason::Overlap);
        EXPECT_EQ(stop.otherWatchId, std::optional{shownDocument()->watchId});
        EXPECT_EQ(stop.wouldGoTo, std::optional{remote("/srv/R5/deploy.sh")});
        EXPECT_TRUE(saves_.empty());
    }

    TEST_F(TrackerDocumentTest, ASaveStillWaitingForItsTurnIsReplacedWithoutStoppingAnyUpload)
    {
        auto* watchUpload = stoppedWatchUploading();
        ASSERT_NE(watchUpload, nullptr);
        ASSERT_TRUE(registerDocument().has_value());
        remote_->cancelledOperations.clear();

        auto first = std::make_shared<std::string const>("first\n");
        const std::weak_ptr<std::string const> firstContent = first;
        ASSERT_TRUE(tracker_->saveDocument(documentId_, std::move(first)).has_value());
        ASSERT_TRUE(runUntilIdle());
        save("second\n");

        EXPECT_TRUE(remote_->cancelledOperations.empty());
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Stopped}}));
        // Nothing holds the replaced content until the path frees.
        EXPECT_TRUE(firstContent.expired());
        EXPECT_TRUE(sending().empty());

        const FileTracking::ServerState landed{.mtime = 150u, .size = 8u};
        endUpload(
            *watchUpload, {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = landed}
        );

        // The watch's upload that landed is a change the user is shown, never one silently replaced.
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "second\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, read_);
        conflictWith(landed);
        EXPECT_EQ(outcomes(), (decltype(outcomes()){{1u, Outcome::Stopped}, {2u, Outcome::Conflict}}));
    }
}
