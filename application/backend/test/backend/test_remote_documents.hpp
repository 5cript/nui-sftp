#pragma once

#include "test_tracker_documents.hpp"

#include <backend/documents/document_store_rpc.hpp>
#include <backend/documents/remote_documents.hpp>
#include <backend/file_tracking/failure_reason.hpp>
#include <remote_io/async/processing_thread.hpp>
#include <remote_io/fake_remote_file_system.hpp>
#include <utility/localized_message.hpp>

#include <nui/base64/base64.hpp>
#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace Test
{
    /**
     * @brief Remote documents of the editor, read through a fake file system and saved through the tracker.
     */
    class RemoteDocumentsTest : public TrackerDocumentTest
    {
      protected:
        using Opened = std::expected<Documents::OpenedRemoteDocument, Documents::OpenError>;
        using Saved = std::expected<void, Documents::SaveError>;
        using OpenFailure = SharedData::DocumentOpenFailure;
        using SaveFailure = SharedData::DocumentSaveFailure;

        static constexpr std::uintmax_t sizeLimit{64u};
        const std::string content_{"echo hi\n"};
        Ids::SessionId sessionId_{Ids::makeSessionId("session")};
        RemoteIo::ProcessingThread processingThread_{};
        std::unique_ptr<RemoteIo::ProcessingStrand> processingStrand_{processingThread_.createStrand()};
        std::shared_ptr<RemoteIo::Test::FakeRemoteFileSystem> fileSystem_{};
        bool connected_{true};
        /** @brief The session before startNextSession() with its tracker, while it lives on. */
        Ids::SessionId previousSessionId_{Ids::makeSessionId("previous")};
        std::unique_ptr<FileTracking::Tracker> previousTracker_{};
        std::shared_ptr<Documents::RemoteDocuments> documents_{};
        std::optional<Saved> saved_{};
        std::optional<std::expected<Paths::RemotePath, Documents::SaveError>> savedAs_{};
        /** @brief Made in SetUp(), below the test's root. */
        std::optional<Documents::DocumentBackups> backups_{};
        /** @brief The progress of saves told, by document, bytes sent and bytes in all. */
        std::vector<std::tuple<Ids::DocumentId, std::uint64_t, std::uint64_t>> saveProgress_{};

        void SetUp() override
        {
            TrackerDocumentTest::SetUp();
            backups_.emplace(root_ / "backups");
            processingThread_.start(std::chrono::milliseconds{1});
            makeFileSystem({});
            makeDocuments(std::chrono::seconds{30});
        }

        void TearDown() override
        {
            documents_.reset();
            previousTracker_.reset();
            processingThread_.stop();
            TrackerDocumentTest::TearDown();
        }

        void makeFileSystem(RemoteIo::Test::FakeRemoteFileSystem::Options options, bool resolvesLinks = true)
        {
            options.capabilities = {.symlinks = true, .canonicalPath = resolvesLinks, .probeEntries = true};
            fileSystem_ = std::make_shared<RemoteIo::Test::FakeRemoteFileSystem>(processingStrand_.get(), options);
            fileSystem_->addFile(remote("/srv/deploy.sh"), content_);
        }

        void makeDocuments(std::chrono::milliseconds savingWait)
        {
            documents_ = std::make_shared<Documents::RemoteDocuments>(
                strand_,
                sizeLimit,
                [this](Ids::SessionId const& sessionId) -> std::optional<Documents::RemoteSide>
                {
                    if (connected_ && sessionId == sessionId_)
                        return Documents::RemoteSide{.fileSystem = fileSystem_, .tracker = tracker_.get()};
                    if (previousTracker_ && sessionId == previousSessionId_)
                        return Documents::RemoteSide{.fileSystem = fileSystem_, .tracker = previousTracker_.get()};
                    return std::nullopt;
                },
                [this](Ids::DocumentId const& id, FileTracking::DocumentSaveProgress const& progress)
                {
                    saveProgress_.emplace_back(id, progress.bytesSent, progress.bytesTotal);
                },
                savingWait
            );
        }

        Opened open(std::string const& path = "/srv/deploy.sh", std::optional<std::uintmax_t> sizeLimit = std::nullopt)
        {
            std::optional<Opened> opened;
            documents_->open(
                sessionId_,
                remote(path),
                [&opened](Opened result)
                {
                    opened = std::move(result);
                },
                sizeLimit
            );
            EXPECT_TRUE(runUntil(
                [&opened]()
                {
                    return opened.has_value();
                }
            ));
            return opened.value_or(std::unexpected(Documents::OpenError{.message = "not answered"}));
        }

        Ids::DocumentId openedId(std::string const& path = "/srv/deploy.sh")
        {
            const auto opened = open(path);
            EXPECT_TRUE(opened.has_value()) << (opened ? "" : opened.error().message);
            return opened ? opened->document.id : Ids::DocumentId{};
        }

        /**
         * @brief Starts a save, its answer lands in saved_.
         */
        void startSave(
            Ids::DocumentId const& id,
            std::string bytes,
            Documents::SaveCheck check = Documents::SaveCheck::Unchanged
        )
        {
            saved_.reset();
            documents_->save(
                id,
                std::move(bytes),
                check,
                [this](Saved result)
                {
                    saved_ = std::move(result);
                }
            );
            EXPECT_TRUE(runUntilIdle());
        }

        /**
         * @brief Starts a Save as to @p path, its answer lands in savedAs_.
         */
        void startSaveAs(
            Ids::DocumentId const& id,
            std::string const& path,
            std::string bytes,
            Documents::ExistingFile existing = Documents::ExistingFile::Refuse
        )
        {
            savedAs_.reset();
            documents_->saveAs(
                id,
                remote(path),
                std::move(bytes),
                existing,
                [this](std::expected<Paths::RemotePath, Documents::SaveError> result)
                {
                    savedAs_ = std::move(result);
                }
            );
            flush();
            EXPECT_TRUE(runUntilIdle());
        }

        /**
         * @brief Ends the Save as on its way as @p ended tells and waits for its answer.
         */
        std::expected<Paths::RemotePath, Documents::SaveError> endSaveAs(FileTracking::UploadEnd const& ended)
        {
            endUpload(*sending().front(), ended);
            EXPECT_TRUE(runUntil(
                [this]()
                {
                    return savedAs_.has_value();
                }
            ));
            flush();
            return savedAs_.value_or(std::unexpected(Documents::SaveError{.message = "not answered"}));
        }

        /**
         * @brief Ends the save on its way as @p ended tells and waits for its answer.
         */
        Saved endSave(FileTracking::UploadEnd const& ended)
        {
            endUpload(*sending().front(), ended);
            EXPECT_TRUE(runUntil(
                [this]()
                {
                    return saved_.has_value();
                }
            ));
            return saved_.value_or(std::unexpected(Documents::SaveError{.message = "not answered"}));
        }

        /**
         * @brief Runs what the processing thread and then the strand have queued, without waiting for timers.
         */
        void flush()
        {
            fileSystem_->performPromise([]() {}).get();
            ioc_.restart();
            ioc_.poll();
            fileSystem_->performPromise([]() {}).get();
        }

        /**
         * @brief Ends the session as SessionManager does when its connection is lost.
         */
        void endSession()
        {
            tracker_->shutDown();
            documents_->unbindSession(sessionId_);
            EXPECT_TRUE(runUntilIdle());
        }

        /**
         * @brief Starts the session of a reconnect, with a tracker of its own. The session before lives on as the
         *        previous one, unless it was ended.
         */
        void startNextSession()
        {
            previousSessionId_ = sessionId_;
            previousTracker_ = std::move(tracker_);
            makeTracker();
            sessionId_ = Ids::makeSessionId(sessionId_.value() + "-next");
        }

        std::expected<void, Documents::OpenError> rebind(Ids::DocumentId const& id)
        {
            auto rebound = documents_->rebind(id, sessionId_);
            EXPECT_TRUE(runUntilIdle());
            return rebound;
        }

        FileTracking::ServerState examined(std::string const& path = "/srv/deploy.sh")
        {
            return FileTracking::serverStateOf(fileSystem_->later(RemoteIo::Lstat{.path = remote(path)}).get().value());
        }
    };

    TEST_F(RemoteDocumentsTest, AFileOpensWithItsBytesAndItsFirstSaveExpectsWhatWasExamined)
    {
        const auto opened = open();

        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(opened->document.bytes, content_);
        EXPECT_FALSE(opened->document.readOnly.has_value());
        EXPECT_EQ(opened->path, remote("/srv/deploy.sh"));
        EXPECT_FALSE(opened->unchecked);
        const auto id = opened->document.id;
        ASSERT_EQ(view_->entries.size(), 1u);
        EXPECT_EQ(view_->entries.begin()->second.documentId, std::optional{id});

        startSave(id, "echo new\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->source, "echo new\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined());
        EXPECT_FALSE(saved_.has_value());
        const FileTracking::ServerState saved{.mtime = 200u, .size = 9u};
        EXPECT_TRUE(
            endSave({.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved}).has_value()
        );

        startSave(id, "echo newer\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(RemoteDocumentsTest, SaveAsWritesANewFileAndLaterSavesGoThere)
    {
        const auto id = openedId();

        startSaveAs(id, "/srv/new.sh", "echo new\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/new.sh");
        EXPECT_EQ(sending().front()->source, "echo new\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, std::nullopt) << "no file is expected there";
        const FileTracking::ServerState saved{.mtime = 300u, .size = 9u};
        const auto moved =
            endSaveAs({.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved});
        ASSERT_TRUE(moved.has_value()) << moved.error().message;
        EXPECT_EQ(*moved, remote("/srv/new.sh"));
        ASSERT_EQ(view_->entries.size(), 1u);

        startSave(id, "echo newer\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/new.sh");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(RemoteDocumentsTest, SaveAsReplacesAFileOnlyWhenAskedAndExpectsWhatItFound)
    {
        fileSystem_->addFile(remote("/srv/other.sh"), "other\n");
        const auto id = openedId();

        startSaveAs(id, "/srv/other.sh", "mine\n");
        ASSERT_TRUE(savedAs_.has_value());
        ASSERT_FALSE(savedAs_->has_value());
        EXPECT_EQ(savedAs_->error().failure, SaveFailure::TargetExists);
        EXPECT_TRUE(sending().empty());

        startSaveAs(id, "/srv/other.sh", "mine\n", Documents::ExistingFile::Replace);
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/other.sh");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined("/srv/other.sh"));
    }

    TEST_F(RemoteDocumentsTest, SaveAsRefusesFoldersAndWriteProtectedFilesAndFollowsLinks)
    {
        fileSystem_->addFile(remote("/srv/locked.sh"), "locked\n");
        fileSystem_->setMode(remote("/srv/locked.sh"), std::filesystem::perms{0444});
        fileSystem_->addFile(remote("/srv/target.sh"), "target\n");
        fileSystem_->addSymlink(remote("/home/test/link"), "/srv/target.sh");
        const auto id = openedId();

        startSaveAs(id, "/srv", "mine\n", Documents::ExistingFile::Replace);
        EXPECT_EQ(savedAs_.value().error().failure, SaveFailure::NotAFile);
        startSaveAs(id, "/srv/locked.sh", "mine\n", Documents::ExistingFile::Replace);
        EXPECT_EQ(savedAs_.value().error().failure, SaveFailure::ReadOnly);
        EXPECT_TRUE(sending().empty());

        startSaveAs(id, "/home/test/link", "mine\n", Documents::ExistingFile::Replace);
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/target.sh");
    }

    TEST_F(RemoteDocumentsTest, SaveAsOntoALinkWritesWhereItEndsAlsoWhenTheProbeFollowsLinks)
    {
        makeFileSystem({.probeFollowsLinks = true});
        makeDocuments(std::chrono::seconds{30});
        fileSystem_->addFile(remote("/srv/target.sh"), "target\n");
        fileSystem_->addSymlink(remote("/home/test/link"), "/srv/target.sh");
        const auto id = openedId();

        startSaveAs(id, "/home/test/link", "mine\n", Documents::ExistingFile::Refuse);
        EXPECT_EQ(savedAs_.value().error().failure, SaveFailure::TargetExists);
        startSaveAs(id, "/home/test/link", "mine\n", Documents::ExistingFile::Replace);
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/target.sh");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined("/srv/target.sh"));
    }

    TEST_F(RemoteDocumentsTest, SaveAsOntoALinkWithoutTargetMakesTheTarget)
    {
        fileSystem_->addSymlink(remote("/home/test/deploy"), "/srv/new/deploy.sh");
        const auto id = openedId();

        for (const auto existing : {Documents::ExistingFile::Refuse, Documents::ExistingFile::Replace})
        {
            startSaveAs(id, "/home/test/deploy", "mine\n", existing);
            ASSERT_EQ(sending().size(), 1u);
            EXPECT_EQ(sending().front()->destination, "/srv/new/deploy.sh");
            EXPECT_EQ(sending().front()->upload.expectedDestination->file, std::nullopt)
                << "nothing is there to replace";
            EXPECT_FALSE(endSaveAs({.reason = SharedData::OperationCompletionReason::Canceled}).has_value());
        }
    }

    TEST_F(RemoteDocumentsTest, SaveAsOntoALinkWithoutTargetMakesTheTargetAlsoWhenTheProbeFollowsLinks)
    {
        makeFileSystem({.probeFollowsLinks = true});
        fileSystem_->addSymlink(remote("/home/test/deploy"), "/srv/new/deploy.sh");
        const auto id = openedId();

        startSaveAs(id, "/home/test/deploy", "mine\n", Documents::ExistingFile::Refuse);

        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/new/deploy.sh");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, std::nullopt);
    }

    TEST_F(RemoteDocumentsTest, AFailedSaveAsMovesTheDocumentBackToItsFile)
    {
        const auto id = openedId();
        startSaveAs(id, "/srv/new.sh", "echo new\n");

        const auto failed = endSaveAs(
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::failureInfoOf(
                    SharedData::OperationError{.type = SharedData::OperationErrorType::NotAFile}
                )}
        );

        ASSERT_FALSE(failed.has_value());
        EXPECT_EQ(failed.error().failure, SaveFailure::WriteFailed);
        startSave(id, "echo mine\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->destination, "/srv/deploy.sh");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined());
    }

    TEST_F(RemoteDocumentsTest, AFailedSaveAsTellsWhenTheOldFileWasClaimedMeanwhile)
    {
        const auto id = openedId();
        startSaveAs(id, "/srv/new.sh", "echo new\n");
        ASSERT_TRUE(
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh")).has_value()
        );

        const auto failed = endSaveAs(
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::failureInfoOf(
                    SharedData::OperationError{.type = SharedData::OperationErrorType::NotAFile}
                )}
        );

        ASSERT_FALSE(failed.has_value());
        EXPECT_EQ(failed.error().failure, SaveFailure::WriteFailed);
        ASSERT_TRUE(failed.error().unbound.has_value());
        EXPECT_EQ(
            Utility::parseLocalizedMessage(*failed.error().unbound).key, "backend.fileTracking.documentOverlapsWatch"
        );
    }

    TEST_F(RemoteDocumentsTest, SaveAsOntoAFileAWatchUploadsToIsRefusedAndTheDocumentStays)
    {
        fileSystem_->addFile(remote("/srv/watched.sh"), "watched\n");
        ASSERT_TRUE(
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/watched.sh")).has_value()
        );
        const auto id = openedId();

        startSaveAs(id, "/srv/watched.sh", "mine\n", Documents::ExistingFile::Replace);

        ASSERT_TRUE(savedAs_.has_value());
        ASSERT_FALSE(savedAs_->has_value());
        EXPECT_EQ(savedAs_->error().failure, SaveFailure::WriteFailed);
        EXPECT_EQ(
            Utility::parseLocalizedMessage(savedAs_->error().message).key, "backend.fileTracking.documentOverlapsWatch"
        );
        startSave(id, "echo mine\n");
        EXPECT_EQ(sending().back()->destination, "/srv/deploy.sh");
    }

    TEST_F(RemoteDocumentsTest, TheProgressOfASaveIsToldUntilItsAnswerNotAfterTheDocumentClosed)
    {
        const auto id = openedId();
        startSave(id, "echo new\n");
        progressOf(*sending().front(), 4u, 9u);
        EXPECT_TRUE(endSave({.reason = SharedData::OperationCompletionReason::Completed}).has_value());

        startSave(id, "echo last\n");
        ASSERT_TRUE(documents_->close(id));
        progressOf(*sending().front(), 5u, 10u);

        EXPECT_EQ(saveProgress_, (decltype(saveProgress_){{id, 4u, 9u}}));
    }

    TEST_F(RemoteDocumentsTest, ALinkOpensTheFileItEndsAt)
    {
        fileSystem_->addSymlink(remote("/home/test/deploy"), "/srv/deploy.sh");

        const auto opened = open("/home/test/deploy");

        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(opened->path, remote("/srv/deploy.sh"));
        EXPECT_EQ(opened->document.bytes, content_);
        startSave(opened->document.id, "echo new\n");
        EXPECT_EQ(sending().front()->destination, "/srv/deploy.sh");
    }

    TEST_F(RemoteDocumentsTest, FilesOverTheLimitDirectoriesAndMissingPathsAreRefused)
    {
        fileSystem_->addFile(remote("/srv/limit.txt"), std::string(sizeLimit, 'a'));
        fileSystem_->addFile(remote("/srv/over.txt"), std::string(sizeLimit + 1u, 'a'));

        EXPECT_TRUE(open("/srv/limit.txt").has_value());
        const auto over = open("/srv/over.txt");
        ASSERT_FALSE(over.has_value());
        EXPECT_EQ(over.error().failure, OpenFailure::TooLarge);
        EXPECT_EQ(over.error().size, sizeLimit + 1u);
        EXPECT_EQ(open("/srv").error().failure, OpenFailure::NotAFile);
        EXPECT_EQ(open("/srv/missing.txt").error().failure, OpenFailure::NotFound);
        EXPECT_EQ(view_->entries.size(), 1u);
    }

    TEST_F(RemoteDocumentsTest, AChangedSizeLimitDecidesTheNextOpen)
    {
        fileSystem_->addFile(remote("/srv/eight.txt"), std::string(8u, 'a'));
        documents_->sizeLimit(7u);
        const auto over = open("/srv/eight.txt");
        ASSERT_FALSE(over.has_value());
        EXPECT_EQ(over.error().failure, OpenFailure::TooLarge);

        documents_->sizeLimit(8u);
        EXPECT_TRUE(open("/srv/eight.txt").has_value());
    }

    TEST_F(RemoteDocumentsTest, AnOpenMayAskForALowerSizeLimitButNotAHigherOne)
    {
        fileSystem_->addFile(remote("/srv/eight.txt"), std::string(8u, 'a'));
        fileSystem_->addFile(remote("/srv/over.txt"), std::string(sizeLimit + 1u, 'a'));

        const auto lower = open("/srv/eight.txt", 7u);
        ASSERT_FALSE(lower.has_value());
        EXPECT_EQ(lower.error().failure, OpenFailure::TooLarge);
        EXPECT_EQ(lower.error().size, 8u);
        EXPECT_TRUE(open("/srv/eight.txt", 8u).has_value());
        EXPECT_EQ(open("/srv/over.txt", sizeLimit * 2u).error().failure, OpenFailure::TooLarge);
    }

    TEST_F(RemoteDocumentsTest, AWriteProtectedFileOpensReadOnlyAndRefusesSaves)
    {
        fileSystem_->setMode(remote("/srv/deploy.sh"), std::filesystem::perms{0444});

        const auto opened = open();

        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(opened->document.readOnly, SharedData::DocumentReadOnlyReason::WriteProtected);
        startSave(opened->document.id, "x");
        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::ReadOnly);
        EXPECT_TRUE(sending().empty());
    }

    TEST_F(RemoteDocumentsTest, AnotherUsersFileOpensEditableTheServerDecidesTheSave)
    {
        // As on a chrooted login, whose home belongs to root: whose file it is tells nothing reliable.
        fileSystem_->setOwner(remote("/srv/deploy.sh"), 0u, 0u);

        const auto opened = open();

        ASSERT_TRUE(opened.has_value());
        EXPECT_FALSE(opened->document.readOnly.has_value());
        startSave(opened->document.id, "x");
        EXPECT_EQ(sending().size(), 1u);
    }

    TEST_F(RemoteDocumentsTest, AFileOfATypeTheServerDoesNotTellSavesUnchecked)
    {
        fileSystem_->setType(remote("/srv/deploy.sh"), SharedData::FileType::Unknown);

        const auto opened = open();

        ASSERT_TRUE(opened.has_value());
        EXPECT_TRUE(opened->unchecked);
        startSave(opened->document.id, "echo new\n");
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
    }

    TEST_F(RemoteDocumentsTest, AConflictIsAnsweredByReloadingOrByOverwriting)
    {
        const auto id = openedId();
        startSave(id, "echo mine\n");
        const auto conflict = endSave(
            {.reason = SharedData::OperationCompletionReason::Failed,
                .changedOnServer = true,
                .destinationState = FileTracking::ServerState{.mtime = 300u, .size = 20u}}
        );
        ASSERT_FALSE(conflict.has_value());
        EXPECT_EQ(conflict.error().failure, SaveFailure::Conflict);

        fileSystem_->addFile(remote("/srv/deploy.sh"), "echo theirs\n");
        std::optional<std::expected<Documents::ReloadedDocument, Documents::OpenError>> reloaded;
        documents_->reload(
            id,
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
        EXPECT_EQ((*reloaded)->bytes, "echo theirs\n");
        // Saves keep expecting what was read before until the editor took the text.
        startSave(id, "before taking it\n");
        EXPECT_FALSE(documents_->adoptReload(id, (*reloaded)->revision));
        const FileTracking::ServerState theirs{.mtime = 400u, .size = 12u};
        EXPECT_EQ(
            endSave({.reason = SharedData::OperationCompletionReason::Failed,
                        .changedOnServer = true,
                        .destinationState = theirs})
                .error()
                .failure,
            SaveFailure::Conflict
        );

        reloaded.reset();
        documents_->reload(
            id,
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
        EXPECT_TRUE(documents_->adoptReload(id, (*reloaded)->revision));
        startSave(id, "echo theirs, edited\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined());
        EXPECT_EQ(
            endSave({.reason = SharedData::OperationCompletionReason::Failed,
                        .changedOnServer = true,
                        .destinationState = theirs})
                .error()
                .failure,
            SaveFailure::Conflict
        );

        startSave(id, "echo mine\n", Documents::SaveCheck::Overwrite);
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
    }

    TEST_F(RemoteDocumentsTest, AnOpenWaitsForTheLastSaveOfTheClosedDocumentOfItsFile)
    {
        const auto id = openedId();
        startSave(id, "echo last\n");
        ASSERT_TRUE(documents_->close(id));
        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::Stopped);

        std::optional<Opened> opened;
        documents_->open(
            sessionId_,
            remote("/srv/deploy.sh"),
            [&opened](Opened result)
            {
                opened = std::move(result);
            }
        );
        // The link resolved, the open reached the save on its way: it reads nothing until that ended.
        flush();
        EXPECT_EQ(fileSystem_->started<RemoteIo::CanonicalPath>(), 2u);
        EXPECT_FALSE(opened.has_value());
        EXPECT_EQ(fileSystem_->started<RemoteIo::Lstat>(), 1u) << "the first open's alone";
        endUpload(*sending().front(), {.reason = SharedData::OperationCompletionReason::Completed});

        ASSERT_TRUE(runUntil(
            [&opened]()
            {
                return opened.has_value();
            }
        ));
        EXPECT_TRUE(opened->has_value());
    }

    TEST_F(RemoteDocumentsTest, AnOpenWhoseFileStartedSavingWhileItWasReadIsRefused)
    {
        const auto id = openedId();
        startSave(id, "echo last\n");
        makeFileSystem({}, false);
        std::optional<Opened> opened;

        // The open finds nothing saving and reads, the other tab of the file closes meanwhile.
        documents_->open(
            sessionId_,
            remote("/srv/deploy.sh"),
            [&opened](Opened result)
            {
                opened = std::move(result);
            }
        );
        documents_->close(id);

        ASSERT_TRUE(runUntil(
            [&opened]()
            {
                return opened.has_value();
            }
        ));
        ASSERT_FALSE(opened->has_value());
        EXPECT_EQ(opened->error().failure, OpenFailure::StillSaving);
    }

    TEST_F(RemoteDocumentsTest, AnOpenIsRefusedWhenTheClosedDocumentsSaveDoesNotEndInTime)
    {
        makeDocuments(std::chrono::milliseconds{1});
        const auto id = openedId();
        startSave(id, "echo last\n");
        documents_->close(id);

        const auto opened = open();

        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().failure, OpenFailure::StillSaving);
        EXPECT_EQ(
            opened.error().message, Utility::localizedMessage("backend.fileTracking.stillSaving", "/srv/deploy.sh")
        );
        EXPECT_FALSE(sending().empty());
    }

    TEST_F(RemoteDocumentsTest, AFileAWatchUploadsToIsRefused)
    {
        ASSERT_TRUE(
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh")).has_value()
        );

        const auto opened = open();

        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().failure, OpenFailure::Overlaps);
        EXPECT_EQ(
            Utility::parseLocalizedMessage(opened.error().message).key, "backend.fileTracking.documentOverlapsWatch"
        );
    }

    TEST_F(RemoteDocumentsTest, StopAllLeavesADocumentAndItsSaveOnItsWay)
    {
        const auto id = openedId();
        startSave(id, "echo saving\n");

        tracker_->stopAll();
        ASSERT_TRUE(runUntilIdle());

        EXPECT_FALSE(saved_.has_value());
        EXPECT_TRUE(remote_->cancelledOperations.empty());
        const FileTracking::ServerState saved{.mtime = 200u, .size = 13u};
        EXPECT_TRUE(
            endSave({.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved}).has_value()
        );
        startSave(id, "echo after\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(RemoteDocumentsTest, ASaveWithoutTheServersStateLeavesTheNextExpectingTheLastKnown)
    {
        const auto id = openedId();
        startSave(id, "echo first\n");

        EXPECT_TRUE(endSave({.reason = SharedData::OperationCompletionReason::Completed}).has_value());

        startSave(id, "echo second\n");
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, examined());
    }

    TEST_F(RemoteDocumentsTest, AChangeOnTheServerWithoutItsStateIsAConflict)
    {
        const auto id = openedId();
        startSave(id, "echo mine\n");

        const auto refused =
            endSave({.reason = SharedData::OperationCompletionReason::Failed, .changedOnServer = true});

        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error().failure, SaveFailure::Conflict);
    }

    TEST_F(RemoteDocumentsTest, AFailedUploadTellsItsReason)
    {
        const auto id = openedId();
        startSave(id, "echo mine\n");

        const auto failed = endSave(
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::failureInfoOf(
                    SharedData::OperationError{.type = SharedData::OperationErrorType::NotAFile}
                )}
        );

        ASSERT_FALSE(failed.has_value());
        EXPECT_EQ(failed.error().failure, SaveFailure::WriteFailed);
        EXPECT_EQ(failed.error().uploadFailure, SharedData::UploadFailureReason::Unknown);
        EXPECT_EQ(failed.error().operationError, SharedData::OperationErrorType::NotAFile);
        EXPECT_FALSE(failed.error().message.empty());
    }

    TEST_F(RemoteDocumentsTest, AFileThatGrewPastTheLimitSinceItsStatTellsItsSize)
    {
        fileSystem_->changeOnRead(remote("/srv/deploy.sh"), std::string(100u, 'a'));

        const auto opened = open();

        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().failure, OpenFailure::TooLarge);
        EXPECT_EQ(opened.error().size, 100u);
    }

    TEST_F(RemoteDocumentsTest, AReadTheFileSystemDropsIsNotConnected)
    {
        makeFileSystem({}, false);
        processingThread_.stop();

        const auto opened = open();

        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().failure, OpenFailure::NotConnected);
    }

    TEST_F(RemoteDocumentsTest, ResetClosesEveryDocumentAndAnswersItsSaves)
    {
        fileSystem_->addFile(remote("/srv/other.sh"), "x");
        const auto id = openedId();
        const auto other = openedId("/srv/other.sh");
        startSave(id, "echo last\n");

        documents_->reset();

        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::Stopped);
        EXPECT_FALSE(documents_->contains(id));
        EXPECT_FALSE(documents_->contains(other));
        EXPECT_FALSE(tracker_->saveDocument(other, std::make_shared<std::string const>("x")).has_value());
    }

    TEST_F(RemoteDocumentsTest, ADocumentOfASessionThatEndedHearsItsSaveStoppedAndRefusesSaves)
    {
        const auto id = openedId();
        startSave(id, "echo saving\n");

        // As SessionManager ends a session.
        tracker_->shutDown();
        documents_->unbindSession(sessionId_);
        ASSERT_TRUE(runUntil(
            [this]()
            {
                return saved_.has_value();
            }
        ));
        EXPECT_EQ(saved_->error().failure, SaveFailure::Stopped);

        startSave(id, "echo offline\n");
        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::NotConnected);
    }

    TEST_F(RemoteDocumentsTest, AReboundDocumentSavesThroughTheNewSessionExpectingWhatItLastKnew)
    {
        const auto id = openedId();
        startSave(id, "echo saved\n");
        const FileTracking::ServerState saved{.mtime = 200u, .size = 11u};
        ASSERT_TRUE(
            endSave({.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved}).has_value()
        );
        endSession();
        startNextSession();
        // Changed on the server meanwhile: the rebind reads nothing, the next save finds out.
        fileSystem_->addFile(remote("/srv/deploy.sh"), "echo theirs\n");

        ASSERT_TRUE(rebind(id).has_value());

        startSave(id, "echo after\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
        const auto conflict =
            endSave({.reason = SharedData::OperationCompletionReason::Failed, .changedOnServer = true});
        ASSERT_FALSE(conflict.has_value());
        EXPECT_EQ(conflict.error().failure, SaveFailure::Conflict);
    }

    TEST_F(RemoteDocumentsTest, AnUncheckedDocumentStaysUncheckedWhenRebound)
    {
        fileSystem_->setType(remote("/srv/deploy.sh"), SharedData::FileType::Unknown);
        const auto opened = open();
        ASSERT_TRUE(opened.has_value());
        ASSERT_TRUE(opened->unchecked);
        endSession();
        startNextSession();

        ASSERT_TRUE(rebind(opened->document.id).has_value());

        startSave(opened->document.id, "echo after\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_FALSE(sending().front()->upload.expectedDestination.has_value());
    }

    TEST_F(RemoteDocumentsTest, ARebindIsRefusedForAnUnknownDocumentAndWithoutTheSessionTheDocumentStaysUnbound)
    {
        const auto id = openedId();
        endSession();
        startNextSession();
        connected_ = false;

        const auto unknown = documents_->rebind(Ids::generateDocumentId(), sessionId_);
        const auto withoutSession = rebind(id);

        ASSERT_FALSE(unknown.has_value());
        EXPECT_EQ(unknown.error().failure, OpenFailure::UnknownDocument);
        ASSERT_FALSE(withoutSession.has_value());
        EXPECT_EQ(withoutSession.error().failure, OpenFailure::NotConnected);
        startSave(id, "echo offline\n");
        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::NotConnected);
    }

    TEST_F(RemoteDocumentsTest, ARebindToASessionWhereAWatchClaimsTheFileIsRefused)
    {
        const auto id = openedId();
        endSession();
        startNextSession();
        remote_->server["/srv/deploy.sh"] = read_;
        ASSERT_TRUE(
            tracker_->uploadAndWatch(local(root_ / "local" / "notes.txt"), remote("/srv/deploy.sh")).has_value()
        );
        ASSERT_TRUE(runUntilIdle());

        const auto rebound = rebind(id);

        ASSERT_FALSE(rebound.has_value());
        EXPECT_EQ(rebound.error().failure, OpenFailure::Overlaps);
        EXPECT_FALSE(rebound.error().message.empty());
        startSave(id, "echo refused\n");
        ASSERT_TRUE(saved_.has_value());
        EXPECT_EQ(saved_->error().failure, SaveFailure::NotConnected);
    }

    TEST_F(RemoteDocumentsTest, ARebindAwayFromALiveSessionWaitsForItsSaveAndThenExpectsWhatTheSaveLeft)
    {
        const auto id = openedId();
        startSave(id, "echo saving\n");
        auto* const previousRemote = remote_;
        startNextSession();

        const auto whileSaving = rebind(id);

        ASSERT_FALSE(whileSaving.has_value());
        EXPECT_EQ(whileSaving.error().failure, OpenFailure::StillSaving);
        EXPECT_FALSE(saved_.has_value());
        const FileTracking::ServerState saved{.mtime = 200u, .size = 12u};
        auto* const previousUpload = previousRemote->of("upload").front();
        endUpload(
            *previousUpload, {.reason = SharedData::OperationCompletionReason::Completed, .destinationState = saved}
        );
        ASSERT_TRUE(saved_.has_value());
        EXPECT_TRUE(saved_->has_value());
        ASSERT_TRUE(rebind(id).has_value());
        EXPECT_FALSE(previousTracker_->saveDocument(id, std::make_shared<std::string const>("x")).has_value());
        startSave(id, "echo next\n");
        ASSERT_EQ(sending().size(), 1u);
        EXPECT_EQ(sending().front()->upload.expectedDestination->file, saved);
    }

    TEST_F(RemoteDocumentsTest, ARebindWaitsWhileTheLastSaveOfAClosedDocumentGoesToItsFile)
    {
        const auto id = openedId();
        endSession();
        startNextSession();
        const auto other = openedId();
        startSave(other, "echo other\n");
        ASSERT_TRUE(documents_->close(other));

        const auto whileSaving = rebind(id);

        ASSERT_FALSE(whileSaving.has_value());
        EXPECT_EQ(whileSaving.error().failure, OpenFailure::StillSaving);
        endUpload(*sending().front(), {.reason = SharedData::OperationCompletionReason::Completed});
        EXPECT_TRUE(rebind(id).has_value());
    }

    TEST_F(RemoteDocumentsTest, AnOpenWithoutItsSessionIsNotConnected)
    {
        connected_ = false;

        const auto opened = open();

        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().failure, OpenFailure::NotConnected);
    }

    TEST_F(RemoteDocumentsTest, TheRpcServesRemoteDocumentsAndLeavesOthersToTheLocalStore)
    {
        Documents::DocumentStore local{sizeLimit};
        std::optional<nlohmann::json> answer;
        const auto keep = [&answer](nlohmann::json reply)
        {
            answer = std::move(reply);
        };
        const auto answered = [this, &answer]()
        {
            EXPECT_TRUE(runUntil(
                [&answer]()
                {
                    return answer.has_value();
                }
            ));
            return answer.value_or(nlohmann::json{});
        };

        Documents::replyOpenRemote(*documents_, {{"sessionId", sessionId_.value()}, {"path", "relative"}}, keep);
        EXPECT_TRUE(answered().contains("error"));
        answer.reset();
        Documents::replyOpenRemote(*documents_, {{"sessionId", sessionId_.value()}, {"path", "/srv/deploy.sh"}}, keep);
        const auto opened = answered();
        ASSERT_TRUE(opened.at("success").get<bool>());
        EXPECT_EQ(opened.at("path"), "/srv/deploy.sh");
        EXPECT_FALSE(opened.at("unchecked").get<bool>());
        const auto id = opened.at("documentId").get<std::string>();

        answer.reset();
        Documents::replySave(
            local, *documents_, *backups_, {{"documentId", id}, {"data", Nui::base64Encode("x")}}, keep
        );
        EXPECT_FALSE(answer.has_value());
        endUpload(
            *sending().front(),
            {.reason = SharedData::OperationCompletionReason::Failed,
                .failure = FileTracking::UploadFailureInfo{
                    .reason = SharedData::UploadFailureReason::ServerRefused,
                    .operationError = SharedData::OperationErrorType::CannotSetFilePermissions,
                }}
        );
        const auto failed = answered();
        EXPECT_EQ(failed.at("failure"), "WriteFailed");
        EXPECT_EQ(failed.at("uploadFailure"), "ServerRefused");
        EXPECT_EQ(failed.at("operationError"), "CannotSetFilePermissions");

        // An id the remote store does not know goes to the local one.
        const auto localFile = root_ / "local" / "notes.txt";
        const auto localDocument = local.openLocal(Paths::LocalPath::make(localFile).value());
        ASSERT_TRUE(localDocument.has_value());
        answer.reset();
        Documents::replySave(
            local,
            *documents_,
            *backups_,
            {{"documentId", localDocument->id.value()}, {"data", Nui::base64Encode("saved")}},
            keep
        );
        EXPECT_TRUE(answered().at("success").get<bool>());
        std::ifstream stream{localFile, std::ios::binary};
        EXPECT_EQ(std::string(std::istreambuf_iterator<char>{stream}, {}), "saved");
        const auto notRebound = Documents::answerRebind(*documents_, {{"documentId", id}, {"sessionId", "gone"}});
        EXPECT_FALSE(notRebound.at("success").get<bool>());
        EXPECT_EQ(notRebound.at("failure"), "NotConnected");
        // Unbound by the refusal, so this registers it anew.
        EXPECT_TRUE(
            Documents::answerRebind(*documents_, {{"documentId", id}, {"sessionId", sessionId_.value()}})
                .at("success")
                .get<bool>()
        );
        EXPECT_FALSE(Documents::answerClose(local, *documents_, {{"documentId", "unknown"}}).at("success").get<bool>());
        EXPECT_TRUE(Documents::answerClose(local, *documents_, {{"documentId", id}}).at("success").get<bool>());
        EXPECT_FALSE(documents_->contains(Ids::makeDocumentId(id)));
    }
}
