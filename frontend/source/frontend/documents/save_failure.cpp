#include <frontend/documents/save_failure.hpp>

#include <fmt/format.h>

namespace Documents
{
    namespace
    {
        /**
         * @brief A failed upload by its operation's error, nothing for one the reason tells better.
         */
        std::optional<std::string>
        operationErrorReason(SaveFailureTexts const& texts, std::optional<SharedData::OperationErrorType> error)
        {
            if (!error)
                return std::nullopt;
            switch (*error)
            {
                case SharedData::OperationErrorType::NotAFile:
                    return texts.notAFile;
                case SharedData::OperationErrorType::CannotSetFilePermissions:
                    return texts.cannotKeepPermissions;
                case SharedData::OperationErrorType::InvalidPath:
                    return texts.nameTooLong;
                default:
                    return std::nullopt;
            }
        }

        /**
         * @brief @p withoutMessage, or @p withMessage holding the server's @p message where it gave one.
         */
        std::string
        orWithMessage(std::string const& withoutMessage, std::string const& withMessage, std::string const& message)
        {
            if (message.empty())
                return withoutMessage;
            return fmt::format(fmt::runtime(withMessage), message);
        }

        std::string uploadReason(SaveFailureTexts const& texts, SaveFailure const& failure)
        {
            if (auto byError = operationErrorReason(texts, failure.operationError))
                return *std::move(byError);
            if (!failure.uploadFailure)
                return orWithMessage(texts.uploadFailed, texts.uploadFailedWith, failure.message);
            switch (*failure.uploadFailure)
            {
                case SharedData::UploadFailureReason::PermissionDeniedOnServer:
                    return texts.permissionDenied;
                case SharedData::UploadFailureReason::NoSpaceOnServer:
                    return texts.noSpace;
                case SharedData::UploadFailureReason::ConnectionProblem:
                    return texts.connectionProblem;
                case SharedData::UploadFailureReason::NotQueued:
                    return texts.notQueued;
                case SharedData::UploadFailureReason::ServerRefused:
                    return orWithMessage(texts.serverRefused, texts.serverRefusedWith, failure.message);
                case SharedData::UploadFailureReason::LockedLocally:
                case SharedData::UploadFailureReason::PermissionDeniedLocally:
                case SharedData::UploadFailureReason::UnreadableLocally:
                case SharedData::UploadFailureReason::Unknown:
                    break;
            }
            return orWithMessage(texts.uploadFailed, texts.uploadFailedWith, failure.message);
        }
    }

    std::string saveFailureReason(SaveFailureTexts const& texts, SaveFailure const& failure, bool remote)
    {
        if (!remote || !failure.failure)
            return failure.message;
        switch (*failure.failure)
        {
            case SharedData::DocumentSaveFailure::NotConnected:
                return texts.notConnected;
            case SharedData::DocumentSaveFailure::Stopped:
                return texts.stopped;
            case SharedData::DocumentSaveFailure::WriteFailed:
                return uploadReason(texts, failure);
            case SharedData::DocumentSaveFailure::UnknownDocument:
            case SharedData::DocumentSaveFailure::ReadOnly:
            case SharedData::DocumentSaveFailure::Vanished:
            case SharedData::DocumentSaveFailure::Conflict:
            case SharedData::DocumentSaveFailure::TargetExists:
            case SharedData::DocumentSaveFailure::NotAFile:
                break;
        }
        return failure.message;
    }
}
