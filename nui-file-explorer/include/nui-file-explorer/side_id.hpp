#pragma once

#include <string>
#include <utility>

namespace NuiFileExplorer
{
    /**
     * @brief Tells a side from every other one, also from those of other file explorers and other applications.
     */
    class SideId
    {
      public:
        /**
         * @brief The id of no side.
         */
        SideId() = default;

        explicit SideId(std::string value)
            : value_{std::move(value)}
        {}

        std::string const& value() const
        {
            return value_;
        }

        friend bool operator==(SideId const&, SideId const&) = default;

      private:
        std::string value_{};
    };

    /**
     * @brief A new id, a random UUID in lower case. Needs crypto.randomUUID of the page. There is no fallback, a
     * counter would give the sides of two running applications the same ids.
     */
    SideId generateSideId();
}
