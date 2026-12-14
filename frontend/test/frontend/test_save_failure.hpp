#pragma once

#include <frontend/documents/save_failure.hpp>

#include <gtest/gtest.h>

namespace Documents::Test
{
    namespace SaveFailureTestDetail
    {
        inline SaveFailureTexts texts()
        {
            return {
                .vanishedOnServer = "vanished",
                .notConnected = "not connected",
                .stopped = "stopped",
                .notAFile = "not a file",
                .cannotKeepPermissions = "cannot keep permissions",
                .nameTooLong = "name too long",
                .permissionDenied = "permission denied",
                .noSpace = "no space",
                .serverRefused = "refused",
                .serverRefusedWith = "refused: {}",
                .connectionProblem = "connection problem",
                .notQueued = "not queued",
                .uploadFailed = "upload failed",
                .uploadFailedWith = "upload failed: {}",
            };
        }
    }

    using SharedData::DocumentSaveFailure;
    using SharedData::OperationErrorType;
    using SharedData::UploadFailureReason;

    TEST(SaveFailureTests, ALocalSaveFailureIsTheSystemsMessage)
    {
        const auto failure = SaveFailure{.failure = DocumentSaveFailure::Vanished, .message = "No such file"};

        EXPECT_EQ(saveFailureReason(SaveFailureTestDetail::texts(), failure, false), "No such file");
    }

    TEST(SaveFailureTests, ARemoteSaveFailureIsToldByItsFailure)
    {
        const auto texts = SaveFailureTestDetail::texts();
        const auto reasonOf = [&texts](DocumentSaveFailure failure)
        {
            return saveFailureReason(texts, SaveFailure{.failure = failure}, true);
        };

        EXPECT_EQ(reasonOf(DocumentSaveFailure::Vanished), "vanished");
        EXPECT_EQ(reasonOf(DocumentSaveFailure::NotConnected), "not connected");
        EXPECT_EQ(reasonOf(DocumentSaveFailure::Stopped), "stopped");
        EXPECT_EQ(reasonOf(DocumentSaveFailure::WriteFailed), "upload failed");
    }

    TEST(SaveFailureTests, AFailedUploadIsToldByItsOperationsErrorBeforeItsReason)
    {
        const auto texts = SaveFailureTestDetail::texts();
        const auto reasonOf = [&texts](OperationErrorType error)
        {
            return saveFailureReason(
                texts,
                SaveFailure{
                    .failure = DocumentSaveFailure::WriteFailed,
                    .message = "Failure",
                    .uploadFailure = UploadFailureReason::ServerRefused,
                    .operationError = error,
                },
                true
            );
        };

        EXPECT_EQ(reasonOf(OperationErrorType::NotAFile), "not a file");
        EXPECT_EQ(reasonOf(OperationErrorType::CannotSetFilePermissions), "cannot keep permissions");
        EXPECT_EQ(reasonOf(OperationErrorType::InvalidPath), "name too long");
        EXPECT_EQ(reasonOf(OperationErrorType::SftpError), "refused: Failure");
    }

    TEST(SaveFailureTests, AFailedUploadIsToldByItsReasonWithTheServersMessageWhereItSaysTooLittle)
    {
        const auto texts = SaveFailureTestDetail::texts();
        const auto reasonOf = [&texts](UploadFailureReason reason, std::string message)
        {
            return saveFailureReason(
                texts,
                SaveFailure{
                    .failure = DocumentSaveFailure::WriteFailed,
                    .message = std::move(message),
                    .uploadFailure = reason,
                },
                true
            );
        };

        EXPECT_EQ(reasonOf(UploadFailureReason::PermissionDeniedOnServer, "Permission denied"), "permission denied");
        EXPECT_EQ(reasonOf(UploadFailureReason::NoSpaceOnServer, "No space"), "no space");
        EXPECT_EQ(reasonOf(UploadFailureReason::ConnectionProblem, "Socket closed"), "connection problem");
        EXPECT_EQ(reasonOf(UploadFailureReason::NotQueued, "Queue full"), "not queued");
        EXPECT_EQ(reasonOf(UploadFailureReason::ServerRefused, "Quota exceeded"), "refused: Quota exceeded");
        EXPECT_EQ(reasonOf(UploadFailureReason::ServerRefused, ""), "refused");
        EXPECT_EQ(reasonOf(UploadFailureReason::Unknown, "Odd"), "upload failed: Odd");
        EXPECT_EQ(reasonOf(UploadFailureReason::Unknown, ""), "upload failed");
    }
}
