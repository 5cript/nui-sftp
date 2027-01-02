#pragma once

#include <remote_io/async/transfer_context.hpp>

#include <atomic>

namespace RemoteIo
{
    /**
     * @brief The context of a copy on the server. A canceled copy ends at once, but the server may still work for it.
     *
     *        The observer hears of the end, and once more when the copy settled. Both can happen at the same time: the
     *        end by cancel() on the thread that cancels, the other on the processing thread. So an observer should
     *        only wake somebody who then looks at the state, and not act on what it finds itself.
     */
    class CopyContext : public AsyncTransferContext
    {
      public:
        using AsyncTransferContext::AsyncTransferContext;

        /**
         * @brief Whether nothing happens to the destination on behalf of the copy any more: it is complete, or what
         *        the copy created is removed as far as the connection allowed it. Until then nobody else should write
         *        there. Always follows the end, at the latest when the connection is closed.
         */
        bool settled() const
        {
            return settled_.load();
        }

        /**
         * @brief Whether the copy is at its CopyRemoteFile::finalPlace. Then it stays there, also when it was canceled
         *        while the server moved it. Known once the copy settled.
         */
        bool arrived() const
        {
            return arrived_.load();
        }

        void arrive()
        {
            arrived_.store(true);
        }

        /**
         * @brief Whether the server was asked for anything on behalf of the copy. One that failed without it can be
         *        started again.
         */
        bool begun() const
        {
            return begun_.load();
        }

        void begin()
        {
            begun_.store(true);
        }

        /**
         * @brief Whether something incomplete may be left at CopyRemoteFile::destination, because what copied it ended
         *        before it could remove it. Known once the copy settled.
         */
        bool leftBehind() const
        {
            return leftBehind_.load();
        }

        void leaveBehind()
        {
            leftBehind_.store(true);
        }

        /**
         * @brief Marks the ended copy as settled and tells the observer.
         */
        void settle()
        {
            if (!settled_.exchange(true))
                tellObserver();
        }

      private:
        std::atomic_bool settled_{false};
        std::atomic_bool arrived_{false};
        std::atomic_bool begun_{false};
        std::atomic_bool leftBehind_{false};
    };
}
