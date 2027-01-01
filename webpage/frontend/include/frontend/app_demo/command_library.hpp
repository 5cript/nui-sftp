#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief The command history and the snippets, kept as long as the page is open.
     */
    class CommandLibrary
    {
      public:
        /**
         * @param clock Gives the Unix time in seconds.
         */
        explicit CommandLibrary(std::function<std::int64_t()> clock);

        /**
         * @brief Answers a call, named without its "CommandStore::".
         *
         * @return Nothing for a call it does not know.
         */
        std::optional<nlohmann::json> call(std::string_view name, nlohmann::json const& parameters);

      private:
        nlohmann::json record(nlohmann::json const& parameters);
        nlohmann::json sortedHistory(std::string const& order) const;
        nlohmann::json importSnippets(nlohmann::json const& entries);

        std::function<std::int64_t()> clock_;
        nlohmann::json history_;
        nlohmann::json folders_;
        nlohmann::json snippets_;
        std::uint64_t nextId_{1000u};
    };
}
