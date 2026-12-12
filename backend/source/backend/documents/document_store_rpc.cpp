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
    }

    nlohmann::json answerOpen(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto path = RpcHelper::parseLocalPath(parameters.at("path").get<std::string>());
        if (!path)
            throw std::invalid_argument{path.error()};
        const auto opened = store.openLocal(*path);
        if (!opened)
        {
            auto answer = failed(opened.error().failure, opened.error().message);
            answer["size"] = opened.error().size;
            return answer;
        }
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
        const auto saved = store.save(id, Nui::base64Decode(parameters.at("data").get<std::string>()));
        if (!saved)
            return failed(saved.error().failure, saved.error().message);
        return {{"success", true}};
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
