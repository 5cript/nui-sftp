#pragma once

#include <ids/ids.hpp>

#include <mutex>
#include <vector>

/**
 * @brief The connections of the sessions, which a session's close and the app's shutdown cut off from their own thread
 *        before they wait for the strand: work on the strand may wait for a server that does not answer. Thread-safe.
 */
class ConnectionCuts
{
  public:
    /**
     * @brief What a cut reaches: a session's connection.
     */
    class Target
    {
      public:
        Target() = default;
        Target(Target const&) = default;
        Target(Target&&) = default;
        Target& operator=(Target const&) = default;
        Target& operator=(Target&&) = default;
        virtual ~Target() = default;

        /**
         * @brief Cuts the connection off, see RemoteIo::IConnection::cutOff. From any thread, maybe more than once.
         */
        virtual void cutOff() noexcept = 0;
    };

    /**
     * @brief @p target, the one of @p session, can be cut from now on, until forget().
     */
    void add(Ids::SessionId const& session, Target& target);

    /**
     * @brief @p target is about to go: no cut reaches it once this returns, one under way is waited for.
     */
    void forget(Target const& target);

    /**
     * @brief Cuts off the targets of @p session, none when it has none.
     */
    void cut(Ids::SessionId const& session);

    /**
     * @brief Cuts off every target added and not forgotten.
     */
    void cutAll();

  private:
    struct Entry
    {
        Ids::SessionId session;
        Target* target;
    };

    std::mutex mutex_;
    std::vector<Entry> entries_;
};
