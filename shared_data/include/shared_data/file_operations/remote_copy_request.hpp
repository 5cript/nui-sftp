#pragma once

#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>
#include <paths/paths.hpp>

namespace SharedData
{
    /**
     * @brief One item on a server that is copied to another place on it, a directory with its content.
     */
    struct RemoteCopyEntry
    {
        Paths::RemotePath source{};
        /** @brief Where the item ends up, the source itself copies it next to itself under a free name. */
        Paths::RemotePath destination{};
        /**
         * @brief The user agreed to replace this existing destination, a directory is merged with it. Without it a
         *        destination that exists is not touched and the entry fails.
         */
        bool mayOverwrite{false};
    };
    BOOST_DESCRIBE_STRUCT(RemoteCopyEntry, (), (source, destination, mayOverwrite))
}
