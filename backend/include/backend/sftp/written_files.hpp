#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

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
        /** @brief What it writes there, for the user. Empty when no single path tells it. */
        std::string source{};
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
         * @brief Whether another transfer put its file to the destination while this one waited in the line, or one that
         *        was queued before while this one was queued.
         */
        bool othersArrived() const;

        /**
         * @brief The source of the transfer that writes now.
         */
        std::string currentSource() const;

        /**
         * @brief Leaves the line of the destination, which has the file of this transfer now.
         */
        void arrived();

      private:
        std::shared_ptr<WrittenFiles> files_;
        Place destination_;
        std::shared_ptr<Waiter> waiter_;
    };

    WrittenFiles() = default;
    ~WrittenFiles() = default;
    WrittenFiles(WrittenFiles const&) = delete;
    WrittenFiles& operator=(WrittenFiles const&) = delete;
    WrittenFiles(WrittenFiles&&) = delete;
    WrittenFiles& operator=(WrittenFiles&&) = delete;

    /**
     * @brief Notes that @p writer is queued. It holds nobody up before it lines up.
     */
    std::shared_ptr<Turn> queue(Writer writer);

    /**
     * @brief The partial files on @p server of the transfers whose turn it is.
     */
    std::vector<std::string> partialFiles(std::string const& server) const;

  private:
    struct PlaceHash
    {
        std::size_t operator()(Place const& place) const noexcept;
    };

    struct Waiter
    {
        std::string partialFile{};
        std::string source{};
        std::function<void()> wake{};
        /** @brief Grows with each transfer that is queued. */
        std::uint64_t number{0u};
        bool othersArrived{false};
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

    bool isLined(Place const& destination, std::shared_ptr<Waiter> const& waiter) const;
    void leave(Place const& destination, std::shared_ptr<Waiter> const& waiter, bool arrived);

    mutable std::mutex mutex_{};
    /** @brief None is empty. */
    std::unordered_map<Place, Line, PlaceHash> lines_{};
    std::uint64_t queuedCount_{0u};
};
