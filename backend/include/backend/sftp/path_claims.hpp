#pragma once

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
 * the upload that still fills the directory. From any thread.
 *
 * Two that write to the same place do not hold each other up here, their files wait one by one in WrittenFiles.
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
        /** @brief Deletes it, or moves it away. */
        Remove,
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

  private:
    struct Holder;

  public:
    /**
     * @brief The claim of one operation, which holds up later ones until this is destroyed.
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
         * @brief The path of the first claim that is in the way, empty without one.
         */
        std::string awaitedPath() const;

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
     * @param wake Called once nothing is in the way any more, from the thread that left last. It may come late, when
     *        the claim is gone already.
     * @return nullptr without @p uses.
     */
    std::shared_ptr<Claim> claim(Uses const& uses, std::function<void()> wake);

  private:
    /** @brief How a path is used, each with whether its content is meant too. */
    struct Usage
    {
        std::optional<bool> read{};
        std::optional<bool> write{};
        std::optional<bool> remove{};

        bool withContent() const;
    };

    /** @brief How the path of the earlier claim lies to the one of the later. */
    enum class Relation : std::uint8_t
    {
        Same,
        EarlierAbove,
        LaterAbove,
    };

    /** @brief By server and path. */
    using Usages = std::map<std::pair<std::string, std::string>, Usage>;

    struct Holder
    {
        Usages usages{};
        bool removes{false};
        bool writes{false};
        bool readsContent{false};
        std::function<void()> wake{};
        /** @brief The numbers of the earlier claims in the way, with the path of each. */
        std::map<std::uint64_t, std::string> heldUpBy{};
    };

    /**
     * @brief Whether the two can be in each other's way at all. Transfers alone never are, however many files they
     * have.
     */
    static bool mayMeet(Holder const& earlier, Holder const& later);

    static bool isInTheWay(Usage const& earlier, Usage const& later, Relation relation);

    /**
     * @return The path of @p earlier that is in the way of @p later.
     */
    static std::optional<std::string> pathInTheWay(Usages const& earlier, Usages const& later);

    void leave(std::uint64_t number);

    mutable std::mutex mutex_{};
    /** @brief By their number, which grows. */
    std::map<std::uint64_t, std::shared_ptr<Holder>> holders_{};
    std::uint64_t claimCount_{0u};
};
