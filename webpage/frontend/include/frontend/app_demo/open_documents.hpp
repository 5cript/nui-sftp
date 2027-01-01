#pragma once

#include <frontend/app_demo/world.hpp>

#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace NuiSftpPage::AppDemo
{
    class SimulatedSession;

    /**
     * @brief The documents open in the editor of the app.
     */
    class OpenDocuments
    {
      public:
        using FindSession = std::function<SimulatedSession*(std::string const&)>;

        /**
         * @param world Outlives the documents.
         * @param findSession Finds the session a remote document belongs to, nullptr for an unknown one.
         */
        OpenDocuments(World& world, FindSession findSession);

        /**
         * @brief Answers a call, named without its "DocumentStore::".
         *
         * @return False for a call it does not know.
         */
        bool call(std::string_view name, nlohmann::json const& parameters, Reply const& reply);

      private:
        struct Document
        {
            std::string path{};
            /** @brief Empty for a local document. */
            std::string sessionId{};
        };

        void open(nlohmann::json const& parameters, Reply const& reply);
        void save(std::string const& documentId, nlohmann::json const& parameters, Reply const& reply);
        FileTree& treeOf(Document const& document);

        World* world_;
        FindSession findSession_;
        std::map<std::string, Document> documents_{};
    };
}
