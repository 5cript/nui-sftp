#pragma once

#include <shared_data/documents/document_failures.hpp>
#include <shared_data/file_operations/operation_error_type.hpp>
#include <shared_data/file_tracking/upload_failure.hpp>

#include <optional>
#include <string>

namespace Documents
{
    struct SaveFailure
    {
        /** @brief Empty when the request itself failed or the document has no text to save. */
        std::optional<SharedData::DocumentSaveFailure> failure{};
        std::string message{};
        /** @brief WriteFailed of a remote document: why its upload failed. */
        std::optional<SharedData::UploadFailureReason> uploadFailure{};
        /** @brief WriteFailed of a remote document: the upload operation's error, where it told one. */
        std::optional<SharedData::OperationErrorType> operationError{};
    };

    /**
     * @brief The reasons the save failed banner gives for a remote document, each finishing "Could not save: ".
     *        serverRefusedWith and uploadFailedWith take the server's message.
     */
    struct SaveFailureTexts
    {
        std::string vanishedOnServer;
        std::string notConnected;
        std::string stopped;
        std::string notAFile;
        std::string cannotKeepPermissions;
        std::string nameTooLong;
        std::string permissionDenied;
        std::string noSpace;
        std::string serverRefused;
        std::string serverRefusedWith;
        std::string connectionProblem;
        std::string notQueued;
        std::string uploadFailed;
        std::string uploadFailedWith;
    };

    /**
     * @brief Why a save failed, for the banner. A local document's is the system's message; a remote document's is
     *        told apart by the failure, the upload operation's error and the upload's reason, with the server's
     *        message where the reason alone says too little.
     */
    std::string saveFailureReason(SaveFailureTexts const& texts, SaveFailure const& failure, bool remote);
}
