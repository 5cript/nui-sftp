#pragma once

#include <shared_data/file_operations/operation_error.hpp>
#include <ssh/sftp_error.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace SharedData::Test
{
    TEST(OperationErrorTests, EveryWrapperErrorSurvivesJson)
    {
        using RemoteIo::WrapperErrors;
        for (int value = static_cast<int>(WrapperErrors::None); value <= static_cast<int>(WrapperErrors::InvalidPath);
             ++value)
        {
            const RemoteIo::RemoteError error{.message = "refused", .wrapperError = static_cast<WrapperErrors>(value)};
            nlohmann::json json{};
            ASSERT_NO_THROW(json = error) << "wrapper error " << value;
            EXPECT_EQ(json.get<RemoteIo::RemoteError>().wrapperError, error.wrapperError) << "wrapper error " << value;
        }
    }

    TEST(OperationErrorTests, EveryKindSurvivesJson)
    {
        using RemoteIo::RemoteErrorKind;
        for (
            int value = static_cast<int>(RemoteErrorKind::None); value <= static_cast<int>(RemoteErrorKind::Failure);
            ++value
        )
        {
            const RemoteIo::RemoteError error{.kind = static_cast<RemoteErrorKind>(value)};
            nlohmann::json json{};
            ASSERT_NO_THROW(json = error) << "kind " << value;
            EXPECT_EQ(json.get<RemoteIo::RemoteError>().kind, error.kind) << "kind " << value;
        }
    }

    TEST(OperationErrorTests, RemoteErrorReachesTheOtherSide)
    {
        const OperationError error{
            .type = OperationErrorType::SftpError,
            .remoteError = RemoteIo::RemoteError{
                .kind = RemoteIo::RemoteErrorKind::QuotaExceeded,
                .protocol = RemoteIo::Protocol::Ftp,
                .protocolCode = 552,
                .message = "Quota exceeded",
                .wrapperError = RemoteIo::WrapperErrors::ShortWrite,
            },
        };

        const nlohmann::json json = error;
        const auto read = json.get<OperationError>();

        ASSERT_TRUE(read.remoteError.has_value());
        EXPECT_EQ(read.remoteError->kind, RemoteIo::RemoteErrorKind::QuotaExceeded);
        EXPECT_EQ(read.remoteError->protocol, RemoteIo::Protocol::Ftp);
        EXPECT_EQ(read.remoteError->protocolCode, 552);
        EXPECT_EQ(read.remoteError->message, "Quota exceeded");
        EXPECT_EQ(read.remoteError->wrapperError, RemoteIo::WrapperErrors::ShortWrite);
    }

    TEST(OperationErrorTests, ExtraInfoReachesTheOtherSide)
    {
        const OperationError error{
            .type = OperationErrorType::FileExists,
            .remoteError = RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::AlreadyExists, .message = "exists"},
            .extraInfo = "no free name is left",
        };

        const nlohmann::json json = error;
        const auto read = json.get<OperationError>();

        EXPECT_EQ(read.extraInfo, "no free name is left");
        EXPECT_EQ(read.toString(), error.toString());
    }

    TEST(OperationErrorTests, EveryPartEndsWithASingleDot)
    {
        OperationError error{.type = OperationErrorType::CopyFailed, .extraInfo = "Permission denied."};
        EXPECT_EQ(error.toString(), "CopyFailed: Permission denied.");
        error.extraInfo = "Permission denied";
        EXPECT_EQ(error.toString(), "CopyFailed: Permission denied.");
        error.remoteError = RemoteIo::RemoteError{.kind = RemoteIo::RemoteErrorKind::Failure, .message = "Failure."};
        EXPECT_FALSE(error.toString().contains(".."));
    }

    TEST(OperationErrorTests, ErrorWithoutExtraInfoStaysWithout)
    {
        const nlohmann::json json = OperationError{.type = OperationErrorType::UnknownError};

        EXPECT_FALSE(json.get<OperationError>().extraInfo.has_value());
    }

    TEST(OperationErrorTests, StatusCodesOfLaterSftpVersionsHaveNames)
    {
        using SecureShell::SftpError;
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(9), "Invalid handle");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(11), "File already exists");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(14), "No space on file system");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(15), "Quota exceeded");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(18), "Directory not empty");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(31), "No matching byte range lock");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(32), "Unknown error code: 32");
        EXPECT_EQ(SftpError::sftpErrorToComprehensible(-1), "Unknown error code: -1");
    }
}
