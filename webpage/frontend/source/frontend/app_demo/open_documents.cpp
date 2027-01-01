#include <frontend/app_demo/open_documents.hpp>
#include <frontend/app_demo/simulated_session.hpp>

#include <nui/base64/base64.hpp>

#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr std::uint64_t sizeLimit = 10u * 1024u * 1024u;
        constexpr std::chrono::milliseconds openDuration{120};

        nlohmann::json refused(char const* failure, std::string const& message, std::uint64_t size = 0u)
        {
            return {{"success", false}, {"failure", failure}, {"error", message}, {"size", size}};
        }
    }

    OpenDocuments::OpenDocuments(World& world, FindSession findSession)
        : world_{&world}
        , findSession_{std::move(findSession)}
    {}

    FileTree& OpenDocuments::treeOf(Document const& document)
    {
        return document.sessionId.empty() ? world_->local : world_->remote;
    }

    bool OpenDocuments::call(std::string_view name, nlohmann::json const& parameters, Reply const& reply)
    {
        if (name == "reset")
        {
            documents_.clear();
            reply(succeeded());
            return true;
        }
        if (name == "open" || name == "openRemote")
        {
            open(parameters, reply);
            return true;
        }

        const auto documentId = parameters.value("documentId", "");
        const auto position = documents_.find(documentId);
        if (position == documents_.end())
        {
            reply(refused("UnknownDocument", "The document is not open"));
            return true;
        }
        if (name == "save" || name == "saveAs")
            save(documentId, parameters, reply);
        else if (name == "reload")
        {
            auto const* const node = treeOf(position->second).find(position->second.path);
            if (node == nullptr)
                reply(refused("NotFound", position->second.path));
            else
                reply({
                    {"success", true},
                    {"data", Nui::base64Encode(FileTree::bytesOf(*node))},
                    {"revision", std::to_string(node->modified)},
                });
        }
        else if (name == "close")
        {
            if (auto* const session = findSession_(position->second.sessionId); session != nullptr)
                session->endDocument(documentId);
            documents_.erase(position);
            reply(succeeded());
        }
        else if (name == "rebind")
        {
            position->second.sessionId = parameters.value("sessionId", "");
            reply(succeeded());
        }
        else if (name == "adoptReload")
            reply(succeeded());
        else
            return false;
        return true;
    }

    void OpenDocuments::open(nlohmann::json const& parameters, Reply const& reply)
    {
        Document document{
            .path = normalPath(parameters.value("path", "")), .sessionId = parameters.value("sessionId", "")
        };
        auto const* const node = treeOf(document).find(document.path);
        if (node == nullptr)
            return reply(refused("NotFound", document.path));
        if (node->isDirectory)
            return reply(refused("NotAFile", document.path));
        const auto asked = parameters.contains("sizeLimit") ? numberOf(parameters.at("sizeLimit")) : 0u;
        const auto limit = asked == 0u ? sizeLimit : std::min(asked, sizeLimit);
        if (node->size > limit)
            return reply(refused("TooLarge", document.path, node->size));

        const auto documentId = world_->newId();
        const auto isRemote = !document.sessionId.empty();
        nlohmann::json answer{
            {"success", true},
            {"documentId", documentId},
            {"data", Nui::base64Encode(FileTree::bytesOf(*node))},
            {"readOnly", nullptr},
        };
        if (isRemote)
        {
            answer["path"] = document.path;
            answer["unchecked"] = false;
            if (auto* const session = findSession_(document.sessionId); session != nullptr)
                session->trackDocument(documentId, document.path);
        }
        documents_[documentId] = std::move(document);
        world_->later(
            openDuration,
            [this, reply, isRemote, answer = std::move(answer)]()
            {
                reply(answer);
                if (isRemote)
                    world_->reached(Milestone::OpenedDocument);
            }
        );
    }

    void OpenDocuments::save(std::string const& documentId, nlohmann::json const& parameters, Reply const& reply)
    {
        auto& document = documents_.at(documentId);
        auto content = Nui::base64Decode(parameters.at("data").get<std::string>());
        const auto isSavedAs = parameters.contains("path");
        const auto path = isSavedAs ? normalPath(parameters.at("path").get<std::string>()) : document.path;
        if (isSavedAs && treeOf(document).exists(path) && !parameters.value("replace", false))
            return reply(refused("TargetExists", path));
        document.path = path;

        if (auto* const session = findSession_(document.sessionId); session != nullptr)
            return session->saveDocument(
                documentId,
                path,
                std::move(content),
                [reply, path]()
                {
                    reply({{"success", true}, {"path", path}});
                }
            );
        world_->local.write(path, std::move(content), world_->clock());
        reply({{"success", true}, {"path", path}});
        world_->localFileChanged(path);
    }
}
