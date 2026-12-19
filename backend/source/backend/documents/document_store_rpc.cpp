#include <backend/documents/document_backup_rpc.hpp>
#include <backend/documents/document_store_rpc.hpp>
#include <backend/rpc_path_parameters.hpp>
#include <utility/enum_string_convert.hpp>

#include <nui/base64/base64.hpp>

#include <cstdint>
#include <memory>
#include <optional>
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

        SaveCheck checkOf(nlohmann::json const& parameters)
        {
            return parameters.value("overwrite", false) ? SaveCheck::Overwrite : SaveCheck::Unchanged;
        }

        nlohmann::json answerOpened(std::expected<OpenedDocument, OpenError> const& opened)
        {
            if (!opened)
                return openFailed(opened.error());
            return {
                {"success", true},
                {"documentId", opened->id},
                {"data", Nui::base64Encode(opened->bytes)},
                {"readOnly", opened->readOnly ? nlohmann::json(Utility::enumToString(*opened->readOnly)) : nullptr},
            };
        }

        nlohmann::json answerOpenedRemote(std::expected<OpenedRemoteDocument, OpenError> const& opened)
        {
            if (!opened)
                return openFailed(opened.error());
            auto answer = answerOpened(opened->document);
            answer["path"] = opened->path.value();
            answer["unchecked"] = opened->unchecked;
            return answer;
        }

        nlohmann::json answerSaved(std::expected<void, SaveError> const& saved)
        {
            if (saved)
                return {{"success", true}};
            auto answer = failed(saved.error().failure, saved.error().message);
            if (saved.error().uploadFailure)
                answer["uploadFailure"] = Utility::enumToString(*saved.error().uploadFailure);
            if (saved.error().operationError)
                answer["operationError"] = Utility::enumToString(*saved.error().operationError);
            if (saved.error().unbound)
                answer["unbound"] = *saved.error().unbound;
            return answer;
        }

        nlohmann::json answerReloaded(std::expected<ReloadedDocument, OpenError> const& reloaded)
        {
            if (!reloaded)
                return openFailed(reloaded.error());
            return {{"success", true}, {"data", Nui::base64Encode(reloaded->bytes)}, {"revision", reloaded->revision}};
        }

        /**
         * @brief The size limit an open asks for below the store's, as the double click does.
         */
        std::optional<std::uintmax_t> sizeLimitOf(nlohmann::json const& parameters)
        {
            const auto found = parameters.find("sizeLimit");
            if (found == parameters.end() || found->is_null())
                return std::nullopt;
            return found->get<std::uintmax_t>();
        }

        /**
         * @brief @p reply as a Reply that may be copied, it is answered once.
         */
        Reply later(RpcHelper::RpcOnce&& reply)
        {
            return [shared = std::make_shared<RpcHelper::RpcOnce>(std::move(reply))](nlohmann::json answer)
            {
                (*shared)(std::move(answer));
            };
        }
    }

    nlohmann::json answerOpen(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto path = RpcHelper::parseLocalPath(parameters.at("path").get<std::string>());
        if (!path)
            return {{"error", path.error()}};
        return answerOpened(store.openLocal(*path, sizeLimitOf(parameters)));
    }

    nlohmann::json answerSave(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        return answerSaved(
            store.save(id, Nui::base64Decode(parameters.at("data").get<std::string>()), checkOf(parameters))
        );
    }

    nlohmann::json answerSaveAs(DocumentStore& store, nlohmann::json const& parameters)
    {
        const auto path = RpcHelper::parseLocalPath(parameters.at("path").get<std::string>());
        if (!path)
            return {{"error", path.error()}};
        const auto existing = parameters.value("replace", false) ? ExistingFile::Replace : ExistingFile::Refuse;
        return answerSaved(store.saveAs(
            parameters.at("documentId").get<Ids::DocumentId>(),
            *path,
            Nui::base64Decode(parameters.at("data").get<std::string>()),
            existing
        ));
    }

    nlohmann::json answerReload(DocumentStore& store, nlohmann::json const& parameters)
    {
        return answerReloaded(store.reload(parameters.at("documentId").get<Ids::DocumentId>()));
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

    void replyOpenRemote(RemoteDocuments& remote, nlohmann::json const& parameters, Reply reply)
    {
        const auto path = RpcHelper::parseRemotePath(parameters.at("path").get<std::string>());
        if (!path)
            return reply({{"error", path.error()}});
        remote.open(
            Ids::makeSessionId(parameters.at("sessionId").get<std::string>()),
            *path,
            [reply = std::move(reply)](std::expected<OpenedRemoteDocument, OpenError> opened)
            {
                reply(answerOpenedRemote(opened));
            },
            sizeLimitOf(parameters)
        );
    }

    void replySave(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters,
        Reply reply
    )
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        const auto target = remote.saveTargetOf(id);
        if (!target)
            return reply(answerSave(store, parameters));
        // A copy kept while this save goes holds newer text, its save removes it.
        remote.save(
            id,
            Nui::base64Decode(parameters.at("data").get<std::string>()),
            checkOf(parameters),
            [&remote, &backups, id, backup = target->backup, reply = std::move(reply)](
                std::expected<void, SaveError> saved
            )
            {
                if (saved && backup)
                    removeSavedBackup(remote, backups, id, *backup);
                reply(answerSaved(saved));
            }
        );
    }

    void replySaveAs(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters,
        Reply reply
    )
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        const auto target = remote.saveTargetOf(id);
        if (!target)
            return reply(answerSaveAs(store, parameters));
        const auto path = RpcHelper::parseRemotePath(parameters.at("path").get<std::string>());
        if (!path)
            return reply({{"error", path.error()}});
        const auto existing = parameters.value("replace", false) ? ExistingFile::Replace : ExistingFile::Refuse;
        remote.saveAs(
            id,
            *path,
            Nui::base64Decode(parameters.at("data").get<std::string>()),
            existing,
            [&remote, &backups, id, backup = target->backup, reply = std::move(reply)](
                std::expected<Paths::RemotePath, SaveError> saved
            )
            {
                if (!saved)
                    return reply(answerSaved(std::unexpected(std::move(saved.error()))));
                if (backup)
                    removeSavedBackup(remote, backups, id, *backup);
                reply({{"success", true}, {"path", saved->value()}});
            }
        );
    }

    void replyReload(DocumentStore& store, RemoteDocuments& remote, nlohmann::json const& parameters, Reply reply)
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        if (!remote.contains(id))
            return reply(answerReload(store, parameters));
        remote.reload(
            id,
            [reply = std::move(reply)](std::expected<ReloadedDocument, OpenError> reloaded)
            {
                reply(answerReloaded(reloaded));
            }
        );
    }

    nlohmann::json answerAdoptReload(
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups,
        nlohmann::json const& parameters
    )
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        const auto target = remote.saveTargetOf(id);
        if (!target)
            return answerAdoptReload(store, parameters);
        const auto adopted = remote.adoptReload(id, parameters.at("revision").get<std::string>());
        if (adopted && target->backup)
            removeSavedBackup(remote, backups, id, *target->backup);
        return {{"success", adopted}};
    }

    nlohmann::json answerClose(DocumentStore& store, RemoteDocuments& remote, nlohmann::json const& parameters)
    {
        const auto id = parameters.at("documentId").get<Ids::DocumentId>();
        return {{"success", remote.close(id) || store.close(id)}};
    }

    nlohmann::json answerRebind(RemoteDocuments& remote, nlohmann::json const& parameters)
    {
        const auto rebound = remote.rebind(
            parameters.at("documentId").get<Ids::DocumentId>(),
            Ids::makeSessionId(parameters.at("sessionId").get<std::string>())
        );
        if (!rebound)
            return failed(rebound.error().failure, rebound.error().message);
        return {{"success", true}};
    }

    void registerDocumentStoreRpc(
        RpcHelper::StrandRpc& rpc,
        DocumentStore& store,
        RemoteDocuments& remote,
        DocumentBackups& backups
    )
    {
        rpc.on("DocumentStore::open")
            .perform(
                [&store](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerOpen(store, parameters));
                }
            );
        rpc.on("DocumentStore::openRemote")
            .perform(
                [&remote](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    replyOpenRemote(remote, parameters, later(std::move(reply)));
                }
            );
        rpc.on("DocumentStore::save")
            .perform(
                [&store, &remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    replySave(store, remote, backups, parameters, later(std::move(reply)));
                }
            );
        rpc.on("DocumentStore::saveAs")
            .perform(
                [&store, &remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    replySaveAs(store, remote, backups, parameters, later(std::move(reply)));
                }
            );
        rpc.on("DocumentStore::reload")
            .perform(
                [&store, &remote](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    replyReload(store, remote, parameters, later(std::move(reply)));
                }
            );
        rpc.on("DocumentStore::adoptReload")
            .perform(
                [&store, &remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerAdoptReload(store, remote, backups, parameters));
                }
            );
        rpc.on("DocumentStore::close")
            .perform(
                [&store, &remote](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerClose(store, remote, parameters));
                }
            );
        rpc.on("DocumentStore::rebind")
            .perform(
                [&remote](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerRebind(remote, parameters));
                }
            );
        rpc.on("DocumentBackups::keep")
            .perform(
                [&remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerKeepBackup(remote, backups, parameters));
                }
            );
        rpc.on("DocumentBackups::list")
            .perform(
                [&backups](RpcHelper::RpcOnce&& reply)
                {
                    reply(answerListBackups(backups));
                }
            );
        rpc.on("DocumentBackups::remove")
            .perform(
                [&remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerRemoveBackup(remote, backups, parameters));
                }
            );
        rpc.on("DocumentBackups::restore")
            .perform(
                [&remote, &backups](RpcHelper::RpcOnce&& reply, nlohmann::json const& parameters)
                {
                    reply(answerRestoreBackup(remote, backups, parameters));
                }
            );
        rpc.on("DocumentStore::reset")
            .perform(
                [&store, &remote](RpcHelper::RpcOnce&& reply)
                {
                    store.reset();
                    remote.reset();
                    reply({{"success", true}});
                }
            );
    }
}
