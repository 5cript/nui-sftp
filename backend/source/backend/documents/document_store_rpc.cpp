#include <backend/documents/document_store_rpc.hpp>
#include <backend/rpc_path_parameters.hpp>
#include <utility/enum_string_convert.hpp>

#include <nui/base64/base64.hpp>

#include <stdexcept>
#include <string>

namespace Documents
{
    namespace
    {
        template <typename FailureT>
        nlohmann::json failed(FailureT failure, std::string const& message)
        {
            const auto name = Utility::enumToString(failure);
            return {{"success", false}, {"failure", name}, {"error", message.empty() ? name : message}};
        }

        nlohmann::json openFailed(OpenError const& error)
        {
            auto answer = failed(error.failure, error.message);
            answer["size"] = error.size;
            return answer;
        }
    }

    nlohmann::json answerOpen(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto path = RpcHelper::parseLocalPath(parameters.at("path").get<std::string>());
        if (!path)
            throw std::invalid_argument{path.error()};
        const auto opened = store.openLocal(*path);
        if (!opened)
            return openFailed(opened.error());
        return {
            {"success", true},
            {"documentId", opened->id},
            {"data", Nui::base64Encode(opened->bytes)},
            {"readOnly", opened->readOnly ? nlohmann::json(Utility::enumToString(*opened->readOnly)) : nullptr},
        };
    }

    nlohmann::json answerSave(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        const auto check = parameters.value("overwrite", false) ? SaveCheck::Overwrite : SaveCheck::Unchanged;
        const auto saved = store.save(id, Nui::base64Decode(parameters.at("data").get<std::string>()), check);
        if (!saved)
            return failed(saved.error().failure, saved.error().message);
        return {{"success", true}};
    }

    nlohmann::json answerReload(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto reloaded = store.reload(parameters.at("documentId").get<Ids::DocumentId>());
        if (!reloaded)
            return openFailed(reloaded.error());
        return {{"success", true}, {"data", Nui::base64Encode(reloaded->bytes)}, {"revision", reloaded->revision}};
    }

    nlohmann::json answerAdoptReload(DocumentStore& store, nlohmann::json const& parameters)
    {
        return {
            {"success",
                store.adoptReload(
                    parameters.at("documentId").get<Ids::DocumentId>(), parameters.at("revision").get<std::string>()
                )},
        };
    }

    void registerDocumentStoreRpc(RpcHelper::StrandRpc& rpc, DocumentStore& store)
    {
        rpc.on("DocumentStore::open")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerOpen(store, parameters));
                }
            );
        rpc.on("DocumentStore::save")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerSave(store, parameters));
                }
            );
        rpc.on("DocumentStore::reload")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerReload(store, parameters));
                }
            );
        rpc.on("DocumentStore::adoptReload")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerAdoptReload(store, parameters));
                }
            );
        rpc.on("DocumentStore::close")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    store.close(parameters.at("documentId").get<Ids::DocumentId>());
                    reply({{"success", true}});
                }
            );
        rpc.on("DocumentStore::reset")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply)
                {
                    store.reset();
                    reply({{"success", true}});
                }
            );
    }
}
