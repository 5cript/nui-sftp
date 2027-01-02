#pragma once

#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace SharedData
{
    struct LocalDeleteItem
    {
        std::string path{};
        /** @brief What the explorer listed. An item that is something else by now is not deleted. */
        bool isDirectory{false};
    };
    BOOST_DESCRIBE_STRUCT(LocalDeleteItem, (), (path, isDirectory))

    /**
     * @brief Deletes local items in the local operation queue, directories with their content.
     */
    struct LocalDeleteRequest
    {
        std::vector<LocalDeleteItem> items{};
    };
    BOOST_DESCRIBE_STRUCT(LocalDeleteRequest, (), (items))
}
