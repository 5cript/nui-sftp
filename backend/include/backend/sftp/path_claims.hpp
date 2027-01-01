#pragma once

#include <shared_data/file_operations/operation_waits.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief What the operations of the whole app read, write and remove, from their start to their end. A later one waits
 *        for those before it that would get in its way: a delete for the copy that still reads the files, a copy for
 *        the upload that still fills the directory. From any thread.
 *
 * Two that write to the same place do not hold each other up here. The files of transfers wait one by one in
 * WrittenFiles, of local copies the last one wins.
 *
 * One that did not say that it got everything done holds up whoever waits to delete what it leaves, until that is given
 * up: after a failure, a cancel, or whatever else ended it. Also when a move between the two takes it to another place.
 *
 * Paths are '/' separated and compared as they are, see WrittenFiles.
 */
class PathClaims : public std::enable_shared_from_this<PathClaims>
{
  public:
    enum class Purpose : std::uint8_t
    {
        Read,
        Write,
        /** @brief Deletes or replaces it. */
        Remove,
        /** @brief Moves it away. */
        Move,
    };

    struct Use
    {
        /** @brief See WrittenFiles::Place, empty for this machine. */
        std::string server{};
        std::string path{};
        Purpose purpose{Purpose::Read};
        /**
         * @brief Everything below the path is meant as well. Something read without it is a single file, which its
         *        writers replace in one step, so it waits for none of them.
         */
        bool withContent{true};
    };

    using Uses = std::vector<Use>;

    /** @brief A server and a path on it, see Use. */
    using Place = std::pair<std::string, std::string>;

    /**
     * @brief What an operation waits for.
     */
    struct Awaited
    {
        /** @brief A path of the other operation. */
        std::string path{};
        SharedData::AwaitedState state{SharedData::AwaitedState::Running};

        bool operator==(Awaited const&) const = default;
    };

  private:
    struct Holder;

  public:
    /**
     * @brief The claim of one operation, which holds up later ones until this is completed or destroyed. Destroyed
     *        without being completed it counts as failed: those that wait to delete what it still reads or moves stay
     *        held up. They hold up nobody themselves then, they may never go on.
     */
    class Claim
    {
      public:
        Claim(std::shared_ptr<PathClaims> claims, std::uint64_t number, std::shared_ptr<Holder> holder);
        ~Claim();
        Claim(Claim const&) = delete;
        Claim& operator=(Claim const&) = delete;
        Claim(Claim&&) = delete;
        Claim& operator=(Claim&&) = delete;

        /**
         * @brief Whether an earlier claim is in the way.
         */
        bool waits() const;

        /**
         * @brief The claim that is in the way: one that failed before one that was interrupted, before any other.
         */
        Awaited awaited() const;

        /**
         * @brief Replaces what is called, see PathClaims::claim. Look at waits() afterwards.
         */
        void wakeWith(std::function<void()> wake);

        /**
         * @brief Tells those that wait whether the operation lost its connection.
         */
        void interrupted(bool isInterrupted);

        /**
         * @brief The operation got everything done, whoever waits for it alone may go on.
         */
        void complete();

        /**
         * @brief The operation is done with one use of each of @p places. One that means the content too stays: an
         *        interrupted transfer of a directory goes on entry by entry, with the claim of the whole directory.
         */
        void drop(std::vector<Place> const& places);

        /**
         * @brief Lets @p other, which has not begun, wait for this one instead of the other way round. Nothing changes
         *        when this one waits for a third one that waits for @p other.
         */
        void goAheadOf(Claim& other);

      private:
        std::shared_ptr<PathClaims> claims_;
        std::uint64_t number_;
        std::shared_ptr<Holder> holder_;
    };

    PathClaims() = default;
    ~PathClaims() = default;
    PathClaims(PathClaims const&) = delete;
    PathClaims& operator=(PathClaims const&) = delete;
    PathClaims(PathClaims&&) = delete;
    PathClaims& operator=(PathClaims&&) = delete;

    /**
     * @param wake Called once nothing is in the way any more or awaited() names another claim or state, from the thread
     *        that did it. It may come late, when the claim is gone already.
     * @return nullptr without @p uses.
     */
    std::shared_ptr<Claim> claim(Uses const& uses, std::function<void()> wake);

  private:
    /** @brief How a path is used, each with whether its content is meant too. */
    struct Usage
    {
        std::optional<bool> read{};
        std::optional<bool> write{};
        /** @brief Deleted or moved. */
        std::optional<bool> remove{};
        std::optional<bool> move{};
        /** @brief How often it was named, it takes as many drops. */
        std::size_t count{0u};

        bool withContent() const;
    };

    /** @brief How the path of the earlier claim lies to the one of the later. */
    enum class Relation : std::uint8_t
    {
        Same,
        EarlierAbove,
        LaterAbove,
    };

    using Usages = std::map<Place, Usage>;

    /**
     * @brief Whether a use of an earlier claim is in the way of one of a later claim.
     */
    using Meets = bool (*)(Usage const& earlier, Usage const& later, Relation relation);

    /**
     * @brief The first use of an earlier claim that is in the way of a later one.
     */
    struct Blocker
    {
        Place place{};
        /** @brief Where the search found it, and in the uses of which claim. It goes on from there. */
        Place searchedTo{};
        bool searchedEarlier{false};
        /** @brief The earlier claim is gone and was not completed. */
        bool hasFailed{false};
    };

    struct Holder
    {
        Usages usages{};
        bool removes{false};
        bool writes{false};
        bool readsContent{false};
        bool isInterrupted{false};
        std::function<void()> wake{};
        /** @brief By the numbers of the other claims. */
        std::map<std::uint64_t, Blocker> heldUpBy{};
        /** @brief It waits for one that failed, so it may never go on. */
        bool isStuck{false};
    };

    using Wakes = std::vector<std::function<void()>>;

    /**
     * @brief Whether the two can be in each other's way at all. Transfers alone never are, however many files they
     * have.
     */
    static bool mayMeet(Holder const& earlier, Holder const& later);

    static bool isInTheWay(Usage const& earlier, Usage const& later, Relation relation);

    enum class Taking : std::uint8_t
    {
        Deletes,
        Moves,
    };

    /**
     * @brief Whether the later one deletes or moves what the earlier one did not get done: what it reads or moves, or
     *        with @p WasMovedV what it put to its destination.
     */
    template <Taking TakingV, bool WasMovedV>
    static bool takesUndone(Usage const& earlier, Usage const& later, Relation relation);

    /**
     * @param last What was found before @p earlier dropped some of its uses.
     */
    static std::optional<Blocker>
    findInTheWay(Usages const& earlier, Usages const& later, Meets meets, Blocker const* last = nullptr);

    /**
     * @brief Ends the claim @p number. Assumes the lock, as those below do.
     * @param isComplete See Claim::complete.
     */
    void leave(std::uint64_t number, bool isComplete, Wakes& wakes);
    /**
     * @brief Those that wait to delete what @p failed, the claim @p number, did not get done stay held up for good, and
     *        hold up nobody themselves.
     */
    void holdUpDeletes(std::uint64_t number, Holder const& failed, Wakes& wakes);
    /**
     * @brief Nobody waits for the claim @p number any more, but those for which it failed.
     */
    void holdNobodyUp(std::uint64_t number, Wakes& wakes);
    /**
     * @brief Whether the claim @p number waits for @p other, maybe by others.
     */
    bool waitsFor(std::uint64_t number, std::uint64_t other) const;

    mutable std::mutex mutex_{};
    /** @brief By their number, which grows. */
    std::map<std::uint64_t, std::shared_ptr<Holder>> holders_{};
    std::uint64_t claimCount_{0u};
    std::size_t interruptedCount_{0u};
};
