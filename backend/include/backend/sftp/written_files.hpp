#pragma once

#include <atomic>
#include <cstddef>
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
     * @brief The place of a transfer in the line for its destination, which it leaves when this is destroyed.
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
         * @brief Whether the transfer is the first in line and may write.
         */
        bool hasCome() const;

        /**
         * @brief Whether another transfer put its file to the destination while this one waited for it.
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
     * @brief Puts @p writer at the end of the line for its destination.
     * @param wake Called whenever one before it left, from the thread that left. It may come late, when the
     *        turn is gone already.
     */
    std::shared_ptr<Turn> lineUp(Writer writer, std::function<void()> wake);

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
        std::atomic_bool first{false};
        bool othersArrived{false};
    };

    void leave(Place const& destination, std::shared_ptr<Waiter> const& waiter, bool arrived);

    mutable std::mutex mutex_{};
    /** @brief The first of each line writes. No line is empty. */
    std::unordered_map<Place, std::deque<std::shared_ptr<Waiter>>, PlaceHash> lines_{};
};
