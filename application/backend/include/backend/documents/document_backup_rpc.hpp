#pragma once

#include <backend/documents/document_backups.hpp>
#include <backend/documents/remote_documents.hpp>

#include <nlohmann/json.hpp>

namespace Documents
{
    /**
     * @brief "DocumentBackups::keep" with {documentId, data (base64), server (a DocumentBackupServer), mode}: keeps the
     *        bytes of an open remote document with what its saves replace and expect. {success, backup (a
     *        DocumentBackup)}, or {success: false, failure (a DocumentSaveFailure), error}. A document restored from a
     *        backup holds the new one from then on, the old one goes.
     */
    nlohmann::json
    answerKeepBackup(RemoteDocuments& remote, DocumentBackups& backups, nlohmann::json const& parameters);

    /**
     * @brief "DocumentBackups::list": {success, backups (DocumentBackups, oldest first)}.
     */
    nlohmann::json answerListBackups(DocumentBackups const& backups);

    /**
     * @brief "DocumentBackups::remove" with {backupId}: {success}, or {success: false, error}. A document restored from
     *        it stays open.
     */
    nlohmann::json
    answerRemoveBackup(RemoteDocuments& remote, DocumentBackups& backups, nlohmann::json const& parameters);

    /**
     * @brief "DocumentBackups::restore" with {backupId, sessionId}: opens the backup's bytes as a document of the
     *        session, see RemoteDocuments::adoptBackup(). Answered like "DocumentStore::openRemote", plus backup (the
     *        DocumentBackup); a backup that is gone is NotFound, one that cannot be read ReadFailed.
     */
    nlohmann::json
    answerRestoreBackup(RemoteDocuments& remote, DocumentBackups const& backups, nlohmann::json const& parameters);

    /**
     * @brief After the successful save of the document @p id that started while it held @p backup, or its adopted
     *        reload: removes the backup unless the document holds another one by now.
     */
    void removeSavedBackup(
        RemoteDocuments& remote,
        DocumentBackups& backups,
        Ids::DocumentId const& id,
        Ids::DocumentBackupId const& backup
    );
}
