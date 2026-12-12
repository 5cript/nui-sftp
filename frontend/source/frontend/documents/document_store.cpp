#include <frontend/documents/document_store.hpp>
#include <log/log.hpp>
#include <utility/enum_string_convert.hpp>

#include <nui/base64/base64.hpp>
#include <nui/frontend/rpc_client.hpp>
#include <nui/frontend/val.hpp>

#include <stdexcept>
#include <string_view>
#include <utility>

namespace Documents
{
    namespace
    {
        constexpr std::string_view byteOrderMark = "\xEF\xBB\xBF";

        bool succeeded(Nui::val const& reply)
        {
            return reply.hasOwnProperty("success") && reply["success"].as<bool>();
        }

        std::string errorOf(Nui::val const& reply)
        {
            if (reply.hasOwnProperty("error"))
                return reply["error"].as<std::string>();
            return "No answer";
        }

        /**
         * @brief The failure a reply names, nothing when it names none.
         */
        template <typename FailureT>
        std::optional<FailureT> failureOf(Nui::val const& reply)
        {
            if (!reply.hasOwnProperty("failure"))
                return std::nullopt;
            try
            {
                return Utility::enumFromString<FailureT>(reply["failure"].as<std::string>());
            }
            catch (std::invalid_argument const&)
            {
                return std::nullopt;
            }
        }

        Nui::val parametersOf(Ids::DocumentId const& id)
        {
            auto parameters = Nui::val::object();
            parameters.set("documentId", id.value());
            return parameters;
        }

        /**
         * @brief The document of an open reply: its bytes, mode, byte order mark and, in Text mode, its model, which
         *        sets its dirty state and calls @p onDirtyChange.
         */
        std::unique_ptr<Document> documentOf(
            Nui::val const& reply,
            Paths::LocalPath const& path,
            int owner,
            std::function<void(Ids::DocumentId const&, bool)> onDirtyChange
        )
        {
            auto document = std::make_unique<Document>(Document{
                .id = Ids::makeDocumentId(reply["documentId"].as<std::string>()),
                .origin = path,
                .owner = owner,
                .savedBytes = Nui::base64Decode(reply["data"].as<std::string>()),
            });
            if (!reply["readOnly"].isNull())
            {
                document->readOnly =
                    Utility::enumFromString<SharedData::DocumentReadOnlyReason>(reply["readOnly"].as<std::string>());
            }
            document->detection = TextDocument::detect(document->savedBytes);
            if (document->detection.mode != TextDocument::DocumentMode::Text)
                return document;

            std::string_view text{document->savedBytes};
            document->byteOrderMark = text.starts_with(byteOrderMark);
            if (document->byteOrderMark)
                text.remove_prefix(byteOrderMark.size());
            document->model = std::make_unique<MonacoModel>(
                std::string{text},
                "plaintext",
                document->detection.lineEnding.value_or(TextDocument::LineEnding::Lf),
                [rawDocument = document.get(), onDirtyChange = std::move(onDirtyChange)](bool dirty)
                {
                    rawDocument->dirty = dirty;
                    onDirtyChange(rawDocument->id, dirty);
                }
            );
            return document;
        }
    }

    void DocumentStore::reset()
    {
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::reset",
            [](Nui::val const& reply)
            {
                if (!succeeded(reply))
                    Log::error("DocumentStore::reset failed: {}", errorOf(reply));
            }
        );
    }

    void DocumentStore::openLocal(
        Paths::LocalPath const& path,
        int owner,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
    )
    {
        auto parameters = Nui::val::object();
        parameters.set("path", path.toUtf8());
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::open",
            lifetime_.guarded(
                [this, path, owner, onOpened = std::move(onOpened)](Nui::val reply)
                {
                    if (!succeeded(reply))
                    {
                        return onOpened(
                            std::unexpected(
                                OpenFailure{
                                    .failure = failureOf<SharedData::DocumentOpenFailure>(reply),
                                    .message = errorOf(reply),
                                    .size = reply.hasOwnProperty("size")
                                        ? static_cast<std::uintmax_t>(reply["size"].as<double>())
                                        : 0u,
                                }
                            )
                        );
                    }
                    auto document = documentOf(
                        reply,
                        path,
                        owner,
                        lifetime_.guarded(
                            [this](Ids::DocumentId const& id, bool dirty)
                            {
                                openDocuments_.setUnsaved(id, dirty);
                                Nui::globalEventContext.executeActiveEventsImmediately();
                            }
                        )
                    );
                    const auto id = document->id;
                    openDocuments_.add(id, owner);
                    documents_.insert_or_assign(id, std::move(document));
                    onOpened(id);
                }
            ),
            parameters
        );
    }

    void DocumentStore::save(Ids::DocumentId const& id, std::function<void(std::expected<void, SaveFailure>)> onSaved)
    {
        auto* document = find(id);
        if (document == nullptr || !document->model)
            return onSaved(std::unexpected(SaveFailure{.message = "The document has no text to save"}));

        auto bytes = document->byteOrderMark ? std::string{byteOrderMark} : std::string{};
        bytes += document->model->text();
        auto parameters = parametersOf(id);
        parameters.set("data", Nui::base64Encode(bytes));
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::save",
            lifetime_.guarded(
                [this, id, bytes = std::move(bytes), onSaved = std::move(onSaved)](Nui::val reply) mutable
                {
                    if (!succeeded(reply))
                    {
                        return onSaved(
                            std::unexpected(
                                SaveFailure{
                                    .failure = failureOf<SharedData::DocumentSaveFailure>(reply),
                                    .message = errorOf(reply),
                                }
                            )
                        );
                    }
                    if (auto* document = find(id))
                    {
                        document->savedBytes = std::move(bytes);
                        document->model->markSaved();
                    }
                    onSaved({});
                }
            ),
            parameters
        );
    }

    void DocumentStore::close(Ids::DocumentId const& id)
    {
        openDocuments_.remove(id);
        documents_.erase(id);
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::close",
            [](Nui::val const& reply)
            {
                if (!succeeded(reply))
                    Log::error("DocumentStore::close failed: {}", errorOf(reply));
            },
            parametersOf(id)
        );
    }

    void DocumentStore::closeDocumentsOf(int owner)
    {
        for (auto const& id : openDocuments_.documentsOf(owner))
            close(id);
    }

    Document* DocumentStore::find(Ids::DocumentId const& id)
    {
        const auto document = documents_.find(id);
        if (document == documents_.end())
            return nullptr;
        return document->second.get();
    }

    TextDocument::OpenDocuments const& DocumentStore::openDocuments() const
    {
        return openDocuments_;
    }
}
