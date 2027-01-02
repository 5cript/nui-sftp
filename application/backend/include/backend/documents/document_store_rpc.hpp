#pragma once

#include <backend/documents/document_backups.hpp>
#include <backend/documents/document_store.hpp>
#include <backend/documents/remote_documents.hpp>
#include <backend/rpc_helper.hpp>

#include <nlohmann/json.hpp>

#include <functional>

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
     * @brief The answer to "DocumentStore::saveAs" with {documentId, path, data (base64), replace (optional, writes
     *        over a file at path)}: {success}, or {success: false, failure (a DocumentSaveFailure), error}.
     */
    nlohmann::json answerSaveAs(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief The answer to "DocumentStore::reload" with {documentId}: {success, data (base64), revision}, or
     *        {success: false, failure (a DocumentOpenFailure), error, size}.
     */
    nlohmann::json answerReload(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief The answer to "DocumentStore::adoptReload" with {documentId, revision}: {success}, false when the
     *        reload was not adopted.
     */
    nlohmann::json answerAdoptReload(DocumentStore& store, nlohmann::json const& parameters);

    /**
     * @brief Hands an answer back, now or once a remote document's request ended.
     */
    using Reply = std::function<void(nlohmann::json)>;

    /**
     * @brief "DocumentStore::openRemote" with {sessionId, path}: answered like an open, plus path (the file the saves
     *        replace) and unchecked (saves replace whatever the server has); a path that does not parse with {error}.
     */
    void replyOpenRemote(RemoteDocuments& remote, nlohmann::json const& parameters, Reply reply);

    /**
     * @brief "DocumentStore::save": a remote document's through @p remote, whose failed upload adds uploadFailure (an
     *        UploadFailureReason) and operationError (an OperationErrorType) where known, any other like answerSave().
     *        A remote document restored from a backup removes it once saved.
     */
    void replySave(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters,
        Reply reply
    );

    /**
     * @brief "DocumentStore::saveAs": a remote document's through @p remote, with {path} of the file it moved to on
     *        success, any other like answerSaveAs(). A failed one is answered like a save. A remote document restored
     *        from a backup removes it once saved.
     */
    void replySaveAs(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters,
        Reply reply
    );

    /**
     * @brief "DocumentStore::reload": a remote document's through @p remote, any other like answerReload().
     */
    void replyReload(DocumentStore& store, RemoteDocuments& remote, nlohmann::json const& parameters, Reply reply);

    /**
     * @brief "DocumentStore::adoptReload": a remote document's through @p remote, any other like the local overload.
     * A remote document restored from a local copy took the server's text, so that copy goes from @p backups.
     */
    nlohmann::json answerAdoptReload(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters
    );

    /**
     * @brief "DocumentStore::close" with {documentId}: {success}, false for a document neither store knows.
     */
    nlohmann::json answerClose(DocumentStore& store, RemoteDocuments& remote, nlohmann::json const& parameters);

    /**
     * @brief "DocumentStore::rebind" with {documentId, sessionId}: {success}, or {success: false, failure (a
     *        DocumentOpenFailure), error}, see RemoteDocuments::rebind().
     */
    nlohmann::json answerRebind(RemoteDocuments& remote, nlohmann::json const& parameters);

    /**
     * @brief Registers "DocumentStore::open", "::openRemote" with {sessionId, path} (answered like an open, plus path:
     *        the file the saves replace, and unchecked: saves replace whatever the server has), "::save",
     *        "::reload", "::adoptReload", "::close" with {documentId}, "::rebind" with {documentId, sessionId} and
     *        "::reset" on the strand of @p rpc. A
     *        document of @p remote is handled there, any other by @p store. Parameters that do not parse are answered
     *        with {error}. Registers "DocumentBackups::keep", "::list", "::remove" and "::restore" there too, see
     *        document_backup_rpc.hpp.
     */
    void registerDocumentStoreRpc(
        RpcHelper::StrandRpc& rpc,
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups
    );
}
