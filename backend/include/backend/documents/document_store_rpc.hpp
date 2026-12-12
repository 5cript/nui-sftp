#pragma once

#include <backend/documents/document_store.hpp>
#include <backend/rpc_helper.hpp>

#include <nlohmann/json.hpp>

namespace Documents
{
    /**
     * @brief The answer to "DocumentStore::open" with {path}: {success, documentId, data (base64), readOnly (a
     *        DocumentReadOnlyReason or null)}, or {success: false, failure (a DocumentOpenFailure), error, size}.
     */
    nlohmann::json answerOpen(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief The answer to "DocumentStore::save" with {documentId, data (base64), overwrite (optional, writes over
     *        changes made elsewhere)}: {success}, or {success: false, failure (a DocumentSaveFailure), error}.
     */
    nlohmann::json answerSave(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief The answer to "DocumentStore::reload" with {documentId}: {success, data (base64)}, or {success: false,
     *        failure (a DocumentOpenFailure), error, size}.
     */
    nlohmann::json answerReload(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief Registers "DocumentStore::open", "::save", "::reload", "::close" with {documentId} and "::reset" on the
     *        strand of @p rpc. Parameters that do not parse are answered with {error}.
     */
    void registerDocumentStoreRpc(RpcHelper::StrandRpc& rpc, DocumentStore& store);
}
