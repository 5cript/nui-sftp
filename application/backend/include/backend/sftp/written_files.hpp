#pragma once

#include <shared_data/file_operations/compared_state.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class PathClaims;

/**
 * @brief The files the transfers of the whole app write right now, so no two of them write the same one.
 *
 * The transfers to one destination form a line. The first may write, the others wait until it left, in the order they
 * came. From any thread.
 *
 * Paths are compared as they are: the same file through a link, under another name of its server or written by another
 * program is not noticed.
 */
class WrittenFiles : public std::enable_shared_from_this<WrittenFiles>
{
  public:
    /**
     * @brief A file on a server, or on this machine with an empty server.
     */
    struct Place
    {
        /** @brief What tells the server and the login apart from others, see SessionManager. */
        std::string server{};
        std::string path{};

        friend bool operator==(Place const&, Place const&) = default;
    };

    struct Writer
    {
        Place destination{};
        /** @brief The temporary file it writes before that replaces the destination. */
        std::string partialFile{};
        /** @brief What it writes there. The path is empty when no single one tells it. */
        Place source{};
    };

  private:
    struct Waiter;

  public:
    /**
     * @brief What a transfer has to do with its destination, until this is destroyed: it is queued first, lines up once
     *        it wants to write, and leaves the line at its end.
     */
    class Turn
    {
      public:
        Turn(std::shared_ptr<WrittenFiles> files, Place destination, std::shared_ptr<Waiter> waiter);
        ~Turn();
        Turn(Turn const&) = delete;
        Turn& operator=(Turn const&) = delete;
        Turn(Turn&&) = delete;
        Turn& operator=(Turn&&) = delete;

        /**
         * @brief Goes to the end of the line, unless the transfer is in it already.
         * @param wake Called whenever one before it left, from the thread that left. It may come late, when the turn
         *        is gone already.
         * @return Whether the transfer was not in the line yet.
         */
        bool lineUp(std::function<void()> wake);

        /**
         * @brief Whether the transfer waits in the line.
         */
        bool waits() const;

        /**
         * @brief Whether the transfer is the first in line and may write.
         */
        bool hasCome() const;

        /**
         * @brief The file another transfer put to the destination while this one waited in the line, or one that was
         *        queued before while this one was queued. The latest, nothing when there was none.
         */
        std::optional<SharedData::ComparedState> arrivedState() const;

        /**
         * @brief This transfer writes the partial file from now on, what others did with it is over.
         */
        void writes();

        /**
         * @brief Whether another transfer wrote the partial file since this one was queued or wrote it itself, so that
         *        what is there is not its own.
         */
        bool othersWrote() const;

        /**
         * @brief Whether what is in the partial file came from another source, so this transfer may not continue it.
         */
        bool otherSourceWrote() const;

        /**
         * @brief The path of the source of the transfer that writes now.
         */
        std::string currentSource() const;

        /**
         * @brief Leaves the line when no other transfer is in it or queued for it.
         * @return Whether it left. Otherwise the others have to hear what arrived, see arrived().
         */
        bool leaveUnnoticed();

        /**
         * @brief Leaves the line of the destination, which has the file of this transfer now.
         * @param state What the file looks like. Nobody may replace it when that is unknown.
         */
        void arrived(std::optional<SharedData::ComparedState> state);

        /**
         * @brief The same place among the queued transfers, for the time after this one stopped. It hears of the others
         *        from now on until the transfer is queued again, see continues().
         */
        std::shared_ptr<Turn> successor() const;

        /**
         * @brief Takes the place of @p earlier and what it heard, before this one lined up.
         * @return Whether both have the same destination, does nothing otherwise.
         */
        bool continues(Turn const& earlier);

        Place const& destination() const
        {
            return destination_;
        }

        std::string const& partialFile() const;

      private:
        std::shared_ptr<WrittenFiles> files_;
        Place destination_;
        std::shared_ptr<Waiter> waiter_;
    };

    using Turns = std::vector<std::shared_ptr<Turn>>;

    WrittenFiles();
    ~WrittenFiles();
    WrittenFiles(WrittenFiles const&) = delete;
    WrittenFiles& operator=(WrittenFiles const&) = delete;
    WrittenFiles(WrittenFiles&&) = delete;
    WrittenFiles& operator=(WrittenFiles&&) = delete;

    /**
     * @brief Notes that @p writer is queued. It holds nobody up before it lines up. Turn::otherSourceWrote()
     *        holds when a stopped transfer of another source left its partial file.
     */
    std::shared_ptr<Turn> queue(Writer writer);

    /**
     * @brief The partial files on @p server of the transfers whose turn it is.
     */
    std::vector<std::string> partialFiles(std::string const& server) const;

    /**
     * @brief What the operations use as a whole, next to the single files they write.
     */
    PathClaims& claims() const;

  private:
    struct PlaceHash
    {
        std::size_t operator()(Place const& place) const noexcept;
    };

    struct Waiter
    {
        std::string partialFile{};
        Place source{};
        std::function<void()> wake{};
        /** @brief Grows with each transfer that is queued. Turns of the same transfer share it. */
        std::uint64_t number{0u};
        /** @brief Its transfer waited in the line when it stopped, see Turn::successor(). */
        bool stoppedWaiting{false};
        bool wrote{false};
        /** @brief Its transfer stopped and may have left a partial file that is still its own. */
        bool leftPartialFile{false};
        bool othersWrote{false};
        bool otherSourceWrote{false};
        std::optional<SharedData::ComparedState> arrivedState{};
    };

    /**
     * @brief The transfers to one destination.
     */
    struct Line
    {
        /** @brief They do not want to write yet. */
        std::vector<std::shared_ptr<Waiter>> queued{};
        /** @brief The first writes. */
        std::deque<std::shared_ptr<Waiter>> lined{};
    };

    /**
     * @brief Takes @p waiter out of its line and tells the others.
     * @param arrived The file it put to the destination, nothing when it did not or when that is unknown.
     */
    void leave(
        Place const& destination,
        std::shared_ptr<Waiter> const& waiter,
        std::optional<SharedData::ComparedState> const& arrived
    );

    std::shared_ptr<PathClaims> claims_;
    mutable std::mutex mutex_{};
    /** @brief None is empty. */
    std::unordered_map<Place, Line, PlaceHash> lines_{};
    std::uint64_t queuedCount_{0u};
};
