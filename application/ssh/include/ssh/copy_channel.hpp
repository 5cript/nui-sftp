#pragma once

#include <remote_io/async/copy_context.hpp>
#include <remote_io/async/processing_strand.hpp>
#include <remote_io/remote_error.hpp>
#include <remote_io/remote_file_system_operations.hpp>
#include <ssh/async/copy_piece_length.hpp>
#include <ssh/sftp_messages.hpp>

#include <libssh/callbacks.h>
#include <libssh/libssh.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace SecureShell
{
    /**
     * @brief A second SFTP channel of a session that copies files on the server with the extension copy-data. libssh
     *        knows no such request, so it speaks the few messages for that itself. It never waits for the server: a
     *        permanent task of the strand takes the answers as they arrive. The server serves it with a process of its
     *        own, so listings and transfers go on meanwhile.
     *
     *        Once it ended it stays so, whoever needs another copy opens a new one. Everything runs on the processing
     *        thread.
     */
    class CopyChannel : public std::enable_shared_from_this<CopyChannel>
    {
      public:
        using Error = RemoteIo::RemoteError;

        /** @brief How many files are copied at once, the others wait for their turn. */
        static constexpr std::size_t maximumCopiesAtOnce = 64u;
        /**
         * @brief How many pieces of large files the server gets at once, all copies together. It works them off one by
         *        one, so more would only make a pause, a cancel and the small files wait. Two leave no gap.
         */
        static constexpr std::uint64_t piecesAtOnce = 2u;

        /**
         * @brief Starts to open the channel. What goes wrong with that later fails the copies it was given. A server
         *        that takes too long fails them as well, but the channel goes on opening for the next copy: libssh
         *        would forget a channel that is given up, and the server keep it until the connection ends.
         * @param strand Outlives the channel.
         * @param callTimeout How long the server may take to open the channel. A request of a copy may take ten times
         *        as long, a slow disk needs its time for a piece.
         */
        static std::expected<std::shared_ptr<CopyChannel>, Error>
        open(ssh_session session, RemoteIo::ProcessingStrand& strand, std::chrono::microseconds callTimeout);

        ~CopyChannel();
        // The callbacks of libssh point at this object.
        CopyChannel(CopyChannel const&) = delete;
        CopyChannel& operator=(CopyChannel const&) = delete;
        CopyChannel(CopyChannel&&) = delete;
        CopyChannel& operator=(CopyChannel&&) = delete;

        /**
         * @brief Copies a file, see RemoteIo::CopyRemoteFile, and reports on it through @p context.
         */
        void copy(RemoteIo::CopyRemoteFile operation, std::shared_ptr<RemoteIo::CopyContext> context);

        /**
         * @brief Closes the channel and fails the copies that have not ended with @p reason.
         */
        void end(Error const& reason);

        bool ended() const
        {
            return stage_ == Stage::Ended;
        }

      private:
        using TaskStatus = RemoteIo::ProcessingThread::PermanentTaskStatus;
        using NativeChannel = std::unique_ptr<ssh_channel_struct, decltype(&ssh_channel_free)>;
        using Clock = std::chrono::steady_clock;
        using Outcome = RemoteIo::AsyncTransferContext::Outcome;

        enum class Stage
        {
            OpeningChannel,
            RequestingSubsystem,
            AwaitingVersion,
            Open,
            Ended,
        };

        struct Copy
        {
            RemoteIo::CopyRemoteFile operation;
            std::shared_ptr<RemoteIo::CopyContext> context;
            std::optional<std::string> source{};
            std::optional<std::string> destination{};
            /**
             * @brief The file at the destination is this copy's, which removes it unless the copy completes. Removes it
             *        by name, so no other copy to that name may start before.
             */
            bool createdDestination{false};
            std::uint64_t size{0u};
            std::uint64_t copied{0u};
            std::uint64_t pieceInFlight{0u};
            /** @brief The last requests for the content were sent, once they are answered only the move is left. */
            bool finishing{false};
            std::size_t unanswered{0u};
            /** @brief The first thing that went wrong. */
            std::optional<Error> failure{};

            void failWith(Error error)
            {
                if (!failure)
                    failure = std::move(error);
            }
        };
        using Copies = std::list<Copy>;

        enum class Purpose
        {
            StatSource,
            OpenSource,
            OpenDestination,
            LookUpDestination,
            LookUpFinalPlace,
            CopyPiece,
            StatDestination,
            SetAttributes,
            CloseSource,
            CloseDestination,
            Move,
            RemoveDestination,
        };

        struct Request
        {
            Copy* copy;
            Purpose purpose;
        };

        CopyChannel(
            ssh_session session,
            RemoteIo::ProcessingStrand& strand,
            std::chrono::microseconds callTimeout,
            NativeChannel channel
        );

        /**
         * @brief The turn of the permanent task.
         */
        TaskStatus turn();
        /**
         * @brief Goes on with opening the channel as far as the server answered.
         * @return Why the channel cannot be opened.
         */
        std::expected<void, Error> openFurther();
        /**
         * @brief Takes the answers that arrived.
         * @return Why the channel is of no use any more.
         */
        std::expected<void, Error> readAnswers();
        /**
         * @brief Finds the request that is answered.
         */
        std::expected<void, Error> assignAnswer(SftpAnswer const& answer);
        /**
         * @brief Takes the answer to a request of a copy. A failure is that of the copy.
         * @return Why the answer does not fit the request, which ends the channel.
         */
        std::expected<void, Error> applyAnswer(Copy& copy, Purpose purpose, SftpAnswer const& answer);
        /**
         * @brief applyAnswer() for the requests that are answered with attributes or a handle.
         */
        std::expected<void, Error> applyData(Copy& copy, Purpose purpose, SftpAnswer const& answer);
        /**
         * @brief applyAnswer() for the requests that are answered with a status only.
         */
        void applyStatus(Copy& copy, Purpose purpose, SftpStatusAnswer const& status);
        void applyMove(Copy& copy, SftpStatusAnswer const& status);
        void applyPiece(Copy& copy, SftpStatusAnswer const& status);
        /**
         * @brief Drops the copies that were canceled before their turn.
         */
        void dropCanceledCopies();
        void startWaitingCopies();
        /**
         * @brief Whether a copy that ended still has to remove its file at @p destination.
         */
        bool isBeingCleanedUp(Paths::RemotePath const& destination) const;
        bool isBeingWritten(Paths::RemotePath const& destination) const;
        void start(Copy& copy);
        /**
         * @brief Goes on with a copy that waits for no answer. In this order: one at its final place is done, one that
         *        failed or was canceled is cleaned up, one that is finishing is moved or done, a paused one waits, any
         *        other copies its next piece.
         * @return Whether there is nothing left to do for it.
         */
        bool advance(Copy& copy);
        /**
         * @brief Sends the next piece unless the server has enough to do.
         * @return Whether it was sent.
         */
        bool sendNextPiece(Copy& copy);
        void sendFinish(Copy& copy);
        void sendMove(Copy& copy);
        /**
         * @brief Why the copy cannot go to its final place, where @p existing is. Nothing when it may replace that.
         */
        static std::optional<Error> refusalOfPlace(Copy const& copy, SftpAttributesAnswer const& existing);
        /**
         * @brief Whether the copy is complete and where it belongs.
         */
        static bool isDone(Copy const& copy);
        /**
         * @brief Closes the files of a copy that failed or was canceled and removes the one it created.
         * @return Whether that is done.
         */
        bool abandon(Copy& copy);
        void advanceCopies();
        /**
         * @brief Ends the copies that wait for the channel to open, which still may.
         */
        void failWaitingCopies(Error const& reason);
        /**
         * @brief Settles a copy that ended. Its file stays when it is not complete, the log names it then.
         */
        static void settleWithoutCleanup(Copy const& copy);
        /**
         * @brief Ends the channel, or only its copies while it opens, when the server left it without an answer for
         *        too long.
         */
        void giveUpWhenOverdue();
        /**
         * @brief Whether the channel waits for an answer that somebody needs.
         */
        bool awaitsServer() const;
        std::uint32_t request(Copy& copy, Purpose purpose);
        /**
         * @brief Sends as much as the server takes now.
         */
        std::expected<void, Error> send();
        /**
         * @brief The error for a channel that is gone, a lost connection when the whole session is.
         */
        Error endedError(std::string message) const;
        /**
         * @brief How long the server may leave everything unanswered.
         */
        std::chrono::microseconds patience() const;

        /**
         * @brief Takes all data of the channel, whichever call on the session read it from the socket.
         */
        static int onData(
            ssh_session session,
            ssh_channel channel,
            void* data,
            uint32_t length,
            int isStderr,
            void* self
        ) noexcept;
        static void onEnd(ssh_session session, ssh_channel channel, void* self) noexcept;

        ssh_session session_;
        RemoteIo::ProcessingStrand& strand_;
        std::chrono::microseconds callTimeout_;
        NativeChannel channel_;
        ssh_channel_callbacks_struct callbacks_{};
        Stage stage_{Stage::OpeningChannel};
        bool askedToOpen_{false};
        SftpRequests requests_{};
        SftpAnswers answers_{};
        std::uint32_t lastRequestId_{0u};
        std::map<std::uint32_t, Request> unanswered_{};
        /** @brief The length of all pieces in flight that are not shorter than CopyPieceLength::smallest. */
        std::uint64_t bytesInFlight_{0u};
        /** @brief A piece did not fit in this turn, so none of a copy behind it goes. */
        bool largePieceRefused_{false};
        /** @brief When the server last answered or was asked something after a pause. */
        Clock::time_point lastSignOfLife_{Clock::now()};
        CopyPieceLength pieceLength_{};
        std::deque<Copy> waiting_{};
        Copies copies_{};
    };
}
