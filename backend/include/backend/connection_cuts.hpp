#pragma once

#include <remote_io/connection.hpp>

#include <mutex>
#include <vector>

/**
 * @brief The connections of the sessions, which the app's shutdown cuts off from its own thread before it waits for
 *        the strand: work on the strand may wait for a server that does not answer. Thread-safe.
 */
class ConnectionCuts
{
  public:
    /**
     * @brief @p connection can be cut from now on, until forget().
     */
    void add(RemoteIo::IConnection& connection);

    /**
     * @brief @p connection is about to go: no cut reaches it once this returns, one under way is waited for.
     */
    void forget(RemoteIo::IConnection const& connection);

    /**
     * @brief Cuts off every connection added and not forgotten, see RemoteIo::IConnection::cutOff.
     */
    void cutAll();

  private:
    std::mutex mutex_;
    std::vector<RemoteIo::IConnection*> connections_;
};
