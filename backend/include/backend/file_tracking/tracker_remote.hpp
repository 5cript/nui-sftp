#pragma once

#include <backend/file_tracking/tracking_state.hpp>
#include <backend/sftp/upload_source.hpp>
#include <shared_data/file_operations/compared_state.hpp>
#include <shared_data/file_operations/operation_completed.hpp>
#include <shared_data/file_tracking/upload_failure.hpp>
#include <shared_data/file_tracking/watch_progress.hpp>
#include <ids/ids.hpp>
#include <paths/paths.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace FileTracking
{
    /**
     * @brief What a Tracker last knew the server to have at the destination of an upload.
     */
    struct ExpectedDestination
    {
        /** @brief The file the server had there, nothing when it had none. */
        std::optional<ServerState> file{};
        /**
         * @brief A file the server lost is written again. A document holds all of its file, a watch asks first.
         */
        bool recreateWhenGone{false};
    };

    /**
     * @brief What an upload must find at its destination to replace it, from what the tracker expects there. A file
     *        the server lost counts as changed unless @p expected allows recreating it.
     */
    inline std::optional<SharedData::ComparedState> comparedStateOf(std::optional<ExpectedDestination> const& expected)
    {
        if (!expected)
            return std::nullopt;
        if (!expected->file)
            return SharedData::ComparedState{};
        return SharedData::ComparedState{
            .exists = true,
            .type = SharedData::FileType::Regular,
            .size = expected->file->size,
            .mtime = expected->file->mtime,
            .mtimePrecision = expected->file->mtimePrecision,
            .mustStillExist = !expected->recreateWhenGone,
        };
    }

    /**
     * @brief Bytes an upload sends instead of a local file.
     */
    struct UploadContent
    {
        UploadSource::Content bytes;
    };

    /**
     * @brief An upload a Tracker queues, it replaces what the server has at the destination.
     */
    struct UploadRequest
    {
        /** @brief A local file, link or directory, or content, which is never batched with others or continued. */
        std::variant<Paths::LocalPath, UploadContent> source;
        Paths::RemotePath destination;
        /** @brief Refresh the remote listing once it is done. */
        bool refreshListing{false};
        /** @brief Create the directories above the destination that the server lacks. */
        bool createMissingDirectories{false};
        /**
         * @brief Replace a regular file's destination only while the server still has what was expected there, see
         *        UploadEnd::changedOnServer. Unset, whatever it has is replaced.
         */
        std::optional<ExpectedDestination> expectedDestination{};
        /**
         * @brief The destination of a stopped upload of the same file, renamed since: this upload continues the
         *        partial file it kept, see TrackerRemote::cancelUpload().
         */
        std::optional<Paths::RemotePath> continuesPartialOf{};
        /** @brief The id of its operation, see TrackerRemote::cancelOperation(). A new one when unset. */
        std::optional<Ids::OperationId> operationId{};
    };

    /**
     * @brief The local file, link or directory @p request uploads, nothing for content.
     */
    inline Paths::LocalPath const* localSourceOf(UploadRequest const& request)
    {
        return std::get_if<Paths::LocalPath>(&request.source);
    }

    /**
     * @brief What becomes of the partial file of an upload that is stopped, see TrackerRemote::cancelUpload().
     */
    enum class PartialFile
    {
        /** @brief It stays for an upload that continues it, see UploadRequest::continuesPartialOf. */
        Kept,
        Discarded,
    };

    /**
     * @brief A local file an upload wrote to the server.
     */
    struct SentFile
    {
        Paths::LocalPath path;
        /** @brief Its state from before it was read until the upload ended, nothing when it changed meanwhile. */
        std::optional<SourceState> state{};
    };

    /**
     * @brief Why an upload or an entry of it failed.
     */
    struct UploadFailureInfo
    {
        SharedData::UploadFailureReason reason{SharedData::UploadFailureReason::Unknown};
        /** @brief The server's or the system's message, untranslated. */
        std::optional<std::string> detail{};
        /** @brief The error of the upload operation, where one told it (NotAFile, CannotSetFilePermissions, ...). */
        std::optional<SharedData::OperationErrorType> operationError{};
    };

    /**
     * @brief An entry below a directory that its upload left out, the upload may still complete.
     */
    struct FailedUploadEntry
    {
        Paths::LocalPath path;
        UploadFailureInfo failure{};
    };

    /**
     * @brief How a queued upload ended.
     */
    struct UploadEnd
    {
        SharedData::OperationCompletionReason reason{SharedData::OperationCompletionReason::Failed};
        /** @brief The destination no longer held the request's expectedDestination, nothing replaced it. */
        bool changedOnServer{false};
        /**
         * @brief What the server has at the destination after a completed upload of anything but a directory, and
         *        what it has instead of the expected state when changedOnServer. Nothing when it has nothing there or
         *        could not be asked.
         */
        std::optional<ServerState> destinationState{};
        /**
         * @brief The regular files a completed upload wrote to the server, those below a directory too.
         */
        std::vector<SentFile> sentFiles{};
        /** @brief Why a failed upload failed, nothing for one that completed, was cancelled or changedOnServer. */
        std::optional<UploadFailureInfo> failure{};
        /** @brief The entries a directory upload left out. */
        std::vector<FailedUploadEntry> failedEntries{};
    };

    /**
     * @brief How far a queued upload is.
     */
    struct UploadProgress
    {
        std::uint64_t bytesSent{0};
        std::uint64_t bytesTotal{0};
        /** @brief Its files on their way right now. */
        std::vector<SharedData::WatchFileProgress> inFlight{};
        /** @brief Its files that are done, those below a directory too. */
        std::uint64_t filesDone{0};
        /** @brief Its files, those below a directory too, as far as they are known. */
        std::uint64_t fileCount{0};
        /** @brief Every byte of it went to the server, its end follows once its operation ended. */
        bool transferred{false};
    };

    /**
     * @brief The server side of a Tracker: the operation queue of its session, whose operations go ahead of the
     *        queue, and the server's files. Called on the strand of the session.
     */
    class TrackerRemote
    {
      public:
        /**
         * @brief Called once on the strand when a queued operation ended.
         */
        using OnEnded = std::function<void(SharedData::OperationCompletionReason reason)>;

        /**
         * @brief Called once on the strand when a queued upload ended.
         */
        using OnUploadEnded = std::function<void(UploadEnd const& ended)>;

        /**
         * @brief Called on the strand while a queued upload is on its way, never after it ended.
         */
        using OnUploadProgress = std::function<void(UploadProgress const& progress)>;

        TrackerRemote() = default;
        virtual ~TrackerRemote() = default;
        TrackerRemote(TrackerRemote const&) = delete;
        TrackerRemote& operator=(TrackerRemote const&) = delete;
        TrackerRemote(TrackerRemote&&) = delete;
        TrackerRemote& operator=(TrackerRemote&&) = delete;

        /**
         * @brief What the server has at @p path now, nothing when it has nothing there.
         * @return An error when the server could not be asked.
         */
        virtual std::expected<std::optional<ServerState>, std::string> stat(Paths::RemotePath const& path) = 0;

        /**
         * @brief What the server has at @p path itself, a symbolic link not followed, see stat().
         */
        virtual std::expected<std::optional<ServerState>, std::string> linkStat(Paths::RemotePath const& path) = 0;

        /**
         * @brief Queues the download of @p source to @p destination, which must not exist yet.
         */
        virtual std::expected<void, std::string> download(
            Paths::RemotePath const& source,
            Paths::LocalPath const& destination,
            std::uint64_t sizeBytes,
            OnEnded onEnded
        ) = 0;

        /**
         * @brief Queues the upload, a source that is gone by the time it runs ends it without a transfer: its
         *        deletion is mirrored apart. @p onProgress hears how far it is, it may be empty.
         */
        virtual std::expected<void, std::string>
        upload(UploadRequest const& request, OnUploadEnded onEnded, OnUploadProgress onProgress) = 0;

        /**
         * @brief Stops the upload to @p destination that is on its way. It still ends once, never before this call
         *        returned: as cancelled unless it ended first. The partial file it wrote stays for an upload that
         *        continues it or goes, see @p partial. Nothing happens to an upload that is not on its way or cannot
         *        be stopped.
         */
        virtual void cancelUpload(Paths::RemotePath const& destination, PartialFile partial) = 0;

        /**
         * @brief Stops the upload queued as @p operationId, see UploadRequest::operationId, its partial file goes. It
         *        still ends once, never before this call returned: as cancelled unless it ended first.
         */
        virtual void cancelOperation(Ids::OperationId const& operationId) = 0;

        /**
         * @brief Removes the partial file a stopped upload to @p destination kept, see cancelUpload(), @p onEnded
         *        hears when that is done. Nothing is removed when there is none.
         */
        virtual std::expected<void, std::string>
        discardPartialUpload(Paths::RemotePath const& destination, OnEnded onEnded) = 0;

        /**
         * @brief Queues the rename of @p source to @p destination, which never replaces anything.
         */
        virtual std::expected<void, std::string>
        rename(Paths::RemotePath const& source, Paths::RemotePath const& destination, OnEnded onEnded) = 0;

        /**
         * @brief Queues the delete of @p path, a directory only when it is empty.
         */
        virtual std::expected<void, std::string> remove(Paths::RemotePath const& path, OnEnded onEnded) = 0;
    };
}
