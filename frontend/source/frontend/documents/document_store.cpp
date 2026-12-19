#include <frontend/documents/document_store.hpp>
#include <frontend/documents/languages.hpp>
#include <shared_data/documents/document_backup.hpp>
#include <shared_data/error_or_success.hpp>
#include <log/log.hpp>
#include <text_document/byte_order_mark.hpp>
#include <text_document/escape_codec.hpp>
#include <text_document/raw_text_lines.hpp>
#include <utility/enum_string_convert.hpp>
#include <utility/language.hpp>

#include <nlohmann/json.hpp>
#include <nui/base64/base64.hpp>
#include <nui/frontend/rpc_client.hpp>
#include <nui/frontend/utility/functions.hpp>

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>

namespace Documents
{
    namespace
    {
        /** @brief How long the header shows a successful save. */
        constexpr int justSavedMilliseconds = 4000;

        TextDocument::LineEnding lineEndingOf(Persistence::EditorLineEnding ending)
        {
            switch (ending)
            {
                case Persistence::EditorLineEnding::CrLf:
                    return TextDocument::LineEnding::CrLf;
                case Persistence::EditorLineEnding::Lf:
                    break;
            }
            return TextDocument::LineEnding::Lf;
        }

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
         * @brief The error of a reply in the user's language, for errors the user sees.
         */
        std::string shownErrorOf(Nui::val const& reply)
        {
            return language->translate(errorOf(reply));
        }

        /**
         * @brief The enumerator a reply names under @p key, nothing when it names none or an unknown one.
         */
        template <typename EnumT>
        std::optional<EnumT> enumeratorOf(Nui::val const& reply, char const* key)
        {
            if (!reply.hasOwnProperty(key) || !reply[key].isString())
                return std::nullopt;
            return Utility::tryEnumFromString<EnumT>(reply[key].as<std::string>());
        }

        /**
         * @brief The remote path a reply names under @p key, nothing when it names none or one that does not parse.
         */
        std::optional<Paths::RemotePath> remotePathOf(Nui::val const& reply, char const* key)
        {
            if (!reply.hasOwnProperty(key) || !reply[key].isString())
                return std::nullopt;
            auto path = Paths::RemotePath::make(reply[key].as<std::string>());
            if (!path)
                return std::nullopt;
            return *std::move(path);
        }

        std::optional<std::string> decodedBase64(std::string const& encoded)
        {
            try
            {
                return Nui::base64Decode(encoded);
            }
            catch (std::invalid_argument const&)
            {
                return std::nullopt;
            }
        }

        /**
         * @brief The name of @p mode, as a backup records it.
         */
        std::string modeName(TextDocument::DocumentMode mode)
        {
            switch (mode)
            {
                case TextDocument::DocumentMode::RawText:
                    return "RawText";
                case TextDocument::DocumentMode::Hex:
                    return "Hex";
                case TextDocument::DocumentMode::Text:
                    return "Text";
            }
            return "Text";
        }

        std::optional<TextDocument::DocumentMode> modeOfName(std::string_view name)
        {
            if (name == "RawText")
                return TextDocument::DocumentMode::RawText;
            if (name == "Hex")
                return TextDocument::DocumentMode::Hex;
            if (name == "Text")
                return TextDocument::DocumentMode::Text;
            return std::nullopt;
        }

        /**
         * @brief The path a Save as to @p target sends: the local path, or the path on the server.
         */
        std::string targetPathOf(Origin const& target)
        {
            if (auto const* const remote = std::get_if<RemoteOrigin>(&target))
                return remote->path.value();
            return std::get<Paths::LocalPath>(target).toUtf8();
        }

        Nui::val parametersOf(Ids::DocumentId const& id)
        {
            auto parameters = Nui::val::object();
            parameters.set("documentId", id.value());
            return parameters;
        }

        void closeInBackend(Ids::DocumentId const& id)
        {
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

        /**
         * @brief Closes the document a successful open reply names in the backend, for a reply nobody takes.
         */
        void closeAnswered(Nui::val const& reply)
        {
            if (succeeded(reply) && reply.hasOwnProperty("documentId") && reply["documentId"].isString())
                closeInBackend(Ids::makeDocumentId(reply["documentId"].as<std::string>()));
        }

        /**
         * @brief Whether the document is in Raw text and its line endings were lost.
         */
        bool linesLost(Document const& document)
        {
            return document.rawText && !document.rawText->lines().tracking();
        }

        SaveProblem problemOf(SaveState state)
        {
            switch (state)
            {
                case SaveState::Failed:
                    return SaveProblem::Failed;
                // The conflict banner stays while its Reload runs.
                case SaveState::Conflict:
                case SaveState::Reloading:
                    return SaveProblem::Conflict;
                case SaveState::Idle:
                case SaveState::Saving:
                    return SaveProblem::None;
            }
            return SaveProblem::None;
        }

        /**
         * @brief Tells the views that a Raw text document's lines changed, and takes their facts once those changed.
         */
        void updateRawTextFacts(Document& document)
        {
            if (!document.rawText)
                return;
            document.rawTextChanges = document.rawTextChanges.value() + 1u;
            if (auto facts = document.rawText->facts(); facts != document.rawTextFacts.value())
                document.rawTextFacts = std::move(facts);
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Whether a save or a reload of the document is under way.
         */
        bool busy(Document const& document)
        {
            const auto state = document.saveState.value();
            return state == SaveState::Saving || state == SaveState::Reloading;
        }

        /**
         * @brief The mode of the document's model, nothing when it has none.
         */
        std::optional<TextDocument::DocumentMode> modelModeOf(Document const& document)
        {
            if (document.rawText)
                return TextDocument::DocumentMode::RawText;
            if (document.model)
                return TextDocument::DocumentMode::Text;
            return std::nullopt;
        }

        /**
         * @brief The offset of the last byte Hex shows, 0 when it shows none.
         */
        std::size_t lastHexOffset(Document const& document)
        {
            const auto size = hexBytesOf(document).size();
            return size == 0u ? 0u : size - 1u;
        }

        /**
         * @brief Keeps the cursor and the selection of Hex on the bytes it shows, after they changed. A selection
         *        wholly past the end ends.
         */
        void clampHexCursor(Document& document)
        {
            const auto last = lastHexOffset(document);
            const auto cursorPast = document.hexCursor.value() > last;
            if (cursorPast)
                document.hexCursor = last;
            const auto anchor = document.hexAnchor.value();
            if (!anchor)
                return;
            if (hexBytesOf(document).empty() || (cursorPast && *anchor > last))
                document.hexAnchor = std::nullopt;
            else if (*anchor > last)
                document.hexAnchor = last;
        }

        void setSaveState(Document& document, SaveState state)
        {
            document.saveState = state;
            if (document.saveProgress.value())
                document.saveProgress = std::nullopt;
            if (const auto problem = problemOf(state); document.saveProblem.value() != problem)
                document.saveProblem = problem;
        }

        SaveFailure saveFailureOf(Nui::val const& reply)
        {
            return SaveFailure{
                .failure = enumeratorOf<SharedData::DocumentSaveFailure>(reply, "failure"),
                .message = shownErrorOf(reply),
                .uploadFailure = enumeratorOf<SharedData::UploadFailureReason>(reply, "uploadFailure"),
                .operationError = enumeratorOf<SharedData::OperationErrorType>(reply, "operationError"),
            };
        }

        OpenFailure openFailureOf(Nui::val const& reply)
        {
            return OpenFailure{
                .failure = enumeratorOf<SharedData::DocumentOpenFailure>(reply, "failure"),
                .message = shownErrorOf(reply),
                .size = reply.hasOwnProperty("size") ? static_cast<std::uintmax_t>(reply["size"].as<double>()) : 0u,
            };
        }

        std::unexpected<OpenFailure> openFailure(std::string message)
        {
            return std::unexpected(OpenFailure{.message = std::move(message)});
        }
    }

    DocumentStore::DocumentStore()
        : saveProgressUnregister_{Nui::RpcClient::autoRegisterFunction(
              "DocumentStore::onSaveProgress",
              [this](Nui::val progress)
              {
                  auto* const document = mutableDocument(Ids::makeDocumentId(progress["documentId"].as<std::string>()));
                  // A save answered meanwhile shows no more progress.
                  if (document == nullptr || document->saveState.value() != SaveState::Saving)
                      return;
                  document->saveProgress = SaveProgress{
                      .bytesSent = static_cast<std::uint64_t>(progress["bytesSent"].as<double>()),
                      .bytesTotal = static_cast<std::uint64_t>(progress["bytesTotal"].as<double>()),
                  };
                  Nui::globalEventContext.executeActiveEventsImmediately();
                  tellSaveFollower(document->id);
              }
          )}
    {}

    void DocumentStore::followSaves(std::function<void(Ids::DocumentId const&)> onSaveChanged)
    {
        saveFollower_ = std::move(onSaveChanged);
    }

    void DocumentStore::tellSaveFollower(Ids::DocumentId const& id)
    {
        // A copy, the follower may stop following.
        if (auto follower = saveFollower_)
            follower(id);
    }

    void DocumentStore::whenIdle(Ids::DocumentId const& id, std::function<void()> onIdle)
    {
        auto const* const document = find(id);
        if (document == nullptr || !busy(*document))
            return onIdle();
        idleWaiters_[id].push_back(std::move(onIdle));
    }

    void DocumentStore::tellIdle(Ids::DocumentId const& id)
    {
        auto const* const document = find(id);
        if (document != nullptr && busy(*document))
            return;
        const auto waiting = idleWaiters_.find(id);
        if (waiting == idleWaiters_.end())
            return;
        // Waiters may wait anew.
        auto waiters = std::move(waiting->second);
        idleWaiters_.erase(waiting);
        for (auto& waiter : waiters)
            waiter();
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
        std::optional<std::uint64_t> sizeLimit,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
    )
    {
        auto parameters = Nui::val::object();
        parameters.set("path", path.toUtf8());
        if (sizeLimit)
            parameters.set("sizeLimit", static_cast<double>(*sizeLimit));
        requestOpen("DocumentStore::open", std::move(parameters), path, owner, std::move(onOpened));
    }

    void DocumentStore::openRemote(
        RemoteOrigin origin,
        int owner,
        std::optional<std::uint64_t> sizeLimit,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
    )
    {
        auto parameters = Nui::val::object();
        parameters.set("sessionId", origin.sessionId.value());
        parameters.set("path", origin.path.value());
        if (sizeLimit)
            parameters.set("sizeLimit", static_cast<double>(*sizeLimit));
        requestOpen("DocumentStore::openRemote", std::move(parameters), std::move(origin), owner, std::move(onOpened));
    }

    void DocumentStore::requestOpen(
        char const* method,
        Nui::val parameters,
        Origin origin,
        int owner,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
    )
    {
        const auto request = nextOpen_++;
        pendingOpens_.emplace(request, owner);
        Nui::RpcClient::callWithBackChannel(
            method,
            lifetime_.guarded(
                [this, request, origin = std::move(origin), owner, onOpened = std::move(onOpened)](Nui::val reply)
                {
                    // Its session slot was closed meanwhile, nobody shows the document.
                    if (pendingOpens_.erase(request) == 0u)
                        return closeAnswered(reply);
                    if (!succeeded(reply))
                        return onOpened(std::unexpected(openFailureOf(reply)));
                    onOpened(add(reply, origin, owner));
                }
            ),
            parameters
        );
    }

    std::expected<Ids::DocumentId, OpenFailure> DocumentStore::add(Nui::val const& reply, Origin origin, int owner)
    {
        if (!reply.hasOwnProperty("documentId") || !reply["documentId"].isString() || !reply.hasOwnProperty("data") ||
            !reply["data"].isString())
        {
            return openFailure("The answer holds no document");
        }
        const auto id = Ids::makeDocumentId(reply["documentId"].as<std::string>());
        if (documents_.contains(id))
        {
            Log::error("DocumentStore::open answered the id of an open document");
            return openFailure("The document is open already");
        }
        auto bytes = decodedBase64(reply["data"].as<std::string>());
        const auto readOnly = enumeratorOf<SharedData::DocumentReadOnlyReason>(reply, "readOnly");
        const auto hasReadOnly = reply.hasOwnProperty("readOnly") && !reply["readOnly"].isNull();
        if (!bytes || readOnly.has_value() != hasReadOnly)
        {
            closeInBackend(id);
            return openFailure(
                bytes ? "The answer names an unknown read-only reason" : "The answer's data is not base64"
            );
        }

        if (auto* remote = std::get_if<RemoteOrigin>(&origin))
        {
            const auto savedTo = remotePathOf(reply, "path");
            if (!savedTo)
            {
                closeInBackend(id);
                return openFailure("The answer names no file to save to");
            }
            remote->savedTo = *savedTo;
        }
        const auto unchecked = reply.hasOwnProperty("unchecked") && reply["unchecked"].as<bool>();
        auto document = std::make_unique<Document>(Document{
            .id = id,
            .origin = std::move(origin),
            .owner = owner,
            .savedBytes = std::move(*bytes),
            .readOnly = readOnly,
            .unchecked = unchecked,
        });
        document->detection = TextDocument::detect(document->savedBytes);
        createModel(*document);
        openDocuments_.add(id, owner);
        documents_.emplace(id, std::move(document));
        TEST_ONLY(documentCount_ = documents_.size();)
        return id;
    }

    std::function<void(bool)> DocumentStore::dirtyFollower(Document& document)
    {
        return lifetime_.guarded(
            [this, rawDocument = &document](bool)
            {
                updateDirty(*rawDocument);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
    }

    void DocumentStore::createModel(Document& document)
    {
        document.lineEnding =
            document.detection.lineEnding.value_or(lineEndingOf(editorOptions_.value().defaultLineEnding));
        switch (document.detection.mode)
        {
            case TextDocument::DocumentMode::Text:
            {
                const auto split = TextDocument::splitByteOrderMark(document.savedBytes);
                document.byteOrderMark = split.byteOrderMark;
                document.savedByteOrderMark = split.byteOrderMark;
                document.language = languageOf(document.origin, split.text);
                makeTextModel(document, std::string{split.text});
                return;
            }
            case TextDocument::DocumentMode::RawText:
            {
                auto decoded = TextDocument::decodeEscaped(document.savedBytes);
                document.byteOrderMark = decoded.byteOrderMark;
                document.savedByteOrderMark = decoded.byteOrderMark;
                document.language = languageOf(document.origin, decoded.text);
                makeRawTextModel(document, TextDocument::splitLines(decoded.text));
                return;
            }
            case TextDocument::DocumentMode::Hex:
                document.mode = TextDocument::DocumentMode::Hex;
                return;
        }
    }

    void DocumentStore::makeTextModel(Document& document, std::string const& text)
    {
        document.model = std::make_unique<MonacoModel>(
            text,
            document.language.value(),
            document.lineEnding.value(),
            dirtyFollower(document),
            [rawDocument = &document](TextDocument::LineEnding lineEnding)
            {
                rawDocument->lineEnding = lineEnding;
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
        document.mode = TextDocument::DocumentMode::Text;
    }

    void DocumentStore::makeRawTextModel(Document& document, TextDocument::SplitText split)
    {
        document.rawText = std::make_unique<RawTextModel>(
            std::move(split),
            document.lineEnding.value(),
            document.language.value(),
            dirtyFollower(document),
            lifetime_.guarded(
                [this, rawDocument = &document]()
                {
                    showLinesLost(*rawDocument);
                }
            ),
            [rawDocument = &document]()
            {
                updateRawTextFacts(*rawDocument);
            }
        );
        document.mode = TextDocument::DocumentMode::RawText;
        updateRawTextFacts(document);
    }

    bool DocumentStore::canSwitchMode(Ids::DocumentId const& id, TextDocument::DocumentMode mode) const
    {
        auto const* const document = find(id);
        if (document == nullptr || busy(*document) || document->mode.value() == mode)
            return false;
        // Back from Hex.
        if (modelModeOf(*document) == mode)
            return true;
        switch (mode)
        {
            case TextDocument::DocumentMode::Text:
                return document->rawText && document->rawTextFacts.value().escapedCount == 0u &&
                    TextDocument::textEndingFor(document->lineEnding.value()).has_value();
            case TextDocument::DocumentMode::RawText:
                return document->rawText == nullptr;
            case TextDocument::DocumentMode::Hex:
                return !linesLost(*document);
        }
        return false;
    }

    void DocumentStore::switchMode(Ids::DocumentId const& id, TextDocument::DocumentMode mode)
    {
        if (!canSwitchMode(id, mode))
            return;
        auto& document = *mutableDocument(id);
        if (mode == TextDocument::DocumentMode::Hex)
        {
            // A read-only document's Hex shows the file, not the endings Text gave it.
            if (!document.readOnly && monacoModelOf(document) != nullptr)
                document.hexBytes = bytesOf(document).value();
            clampHexCursor(document);
            document.hexBytesChanges = document.hexBytesChanges.value() + 1u;
            document.mode = mode;
            Nui::globalEventContext.executeActiveEventsImmediately();
            return;
        }
        std::string{}.swap(document.hexBytes);
        if (modelModeOf(document) == mode)
        {
            document.mode = mode;
            Nui::globalEventContext.executeActiveEventsImmediately();
            return;
        }
        if (mode == TextDocument::DocumentMode::RawText)
        {
            // A read-only document cannot have been edited: its Raw text shows the file, not the endings Text gave it.
            const auto ofFile = document.readOnly || monacoModelOf(document) == nullptr;
            auto decoded = TextDocument::decodeEscaped(ofFile ? document.savedBytes : bytesOf(document).value());
            if (monacoModelOf(document) == nullptr)
                document.language = languageOf(document.origin, decoded.text);
            // Gone once the new model is there, editors showing it show none then.
            const auto textModel = std::move(document.model);
            document.byteOrderMark = decoded.byteOrderMark;
            makeRawTextModel(document, TextDocument::splitLines(decoded.text));
        }
        else
        {
            const auto lost = linesLost(document);
            const auto rawText = std::move(document.rawText);
            document.lineEnding = TextDocument::textEndingFor(document.lineEnding.value()).value();
            makeTextModel(document, rawText->model().text());
            document.rawTextFacts = RawTextFacts{};
            // Saves work again.
            if (lost && document.saveState.value() == SaveState::Failed)
            {
                document.lastSaveFailure = SaveFailure{};
                setSaveState(document, SaveState::Idle);
            }
        }
        if (bytesOf(document) != document.savedBytes)
            monacoModelOf(document)->markUnsaved();
        updateDirty(document);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentStore::showLinesLost(Document& document)
    {
        document.lastSaveFailure = SaveFailure{.message = language->get("documentEditor", "lineEndingsLost")};
        setSaveState(document, SaveState::Failed);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    std::optional<std::string> DocumentStore::bytesOf(Document const& document) const
    {
        if (document.rawText)
            return document.rawText->bytes(document.byteOrderMark.value());
        if (document.model)
            return TextDocument::joinByteOrderMark(document.byteOrderMark.value(), document.model->text());
        return std::nullopt;
    }

    bool DocumentStore::lostItsServer(Ids::DocumentId const& id) const
    {
        auto const* const document = find(id);
        if (document == nullptr || !isRemote(document->origin))
            return false;
        auto const& failure = document->lastSaveFailure;
        if (!failure.failure)
            return false;
        switch (*failure.failure)
        {
            case SharedData::DocumentSaveFailure::NotConnected:
            case SharedData::DocumentSaveFailure::Stopped:
                return true;
            case SharedData::DocumentSaveFailure::WriteFailed:
                return failure.uploadFailure == SharedData::UploadFailureReason::ConnectionProblem;
            default:
                return false;
        }
    }

    void DocumentStore::keepLocalCopy(
        Ids::DocumentId const& id,
        std::function<void(std::expected<void, std::string>)> onKept
    )
    {
        auto const* const document = find(id);
        auto const* const origin = document == nullptr ? nullptr : std::get_if<RemoteOrigin>(&document->origin);
        if (origin == nullptr)
            return onKept(std::unexpected(std::string{"Not a remote document"}));
        const auto bytes = bytesOf(*document);
        if (!bytes)
            return onKept(std::unexpected(language->get("documentEditor", "lineEndingsLost")));
        auto server = Nui::val::object();
        server.set("protocol", origin->server.protocol == RemoteProtocol::Ftp ? "Ftp" : "Sftp");
        server.set("host", origin->server.host);
        server.set("port", origin->server.port);
        server.set("user", origin->server.user);
        auto parameters = parametersOf(id);
        parameters.set("data", Nui::base64Encode(*bytes));
        parameters.set("server", server);
        parameters.set("mode", modeName(document->mode.value()));
        Nui::RpcClient::callWithBackChannel(
            "DocumentBackups::keep",
            [onKept = std::move(onKept)](Nui::val const& reply)
            {
                if (!succeeded(reply))
                    return onKept(std::unexpected(shownErrorOf(reply)));
                onKept({});
            },
            parameters
        );
    }

    bool isBackupOf(SharedData::DocumentBackupServer const& backup, RemoteServer const& server)
    {
        const auto protocol = server.protocol == RemoteProtocol::Ftp ? SharedData::DocumentBackupProtocol::Ftp
                                                                     : SharedData::DocumentBackupProtocol::Sftp;
        return backup.protocol == protocol && backup.host == server.host && backup.port == server.port &&
            backup.user == server.user;
    }

    void DocumentStore::restoreBackups(
        int owner,
        Ids::SessionId const& sessionId,
        RemoteServer const& server,
        std::function<void(Ids::DocumentId const&)> onRestored
    )
    {
        Nui::RpcClient::callWithBackChannel(
            "DocumentBackups::list",
            lifetime_.guarded(
                [this, owner, sessionId, server, onRestored = std::move(onRestored)](
                    SharedData::ErrorOrSuccess<SharedData::DocumentBackupList> const& listed
                )
                {
                    if (!listed)
                        return Log::warn("DocumentStore: the local backups are not listed: {}", *listed.error);
                    for (auto const& backup : listed.backups)
                    {
                        if (!isBackupOf(backup.server, server) || !restoredBackups_.insert(backup.id.value()).second)
                            continue;
                        restoreBackup(
                            owner,
                            sessionId,
                            server,
                            backup,
                            [this, backup, onRestored](std::expected<Ids::DocumentId, OpenFailure> const& restored)
                            {
                                if (restored)
                                    return onRestored(*restored);
                                // The next session to the server tries again.
                                restoredBackups_.erase(backup.id.value());
                                Log::warn(
                                    "DocumentStore: the local backup of '{}' was not restored: {}",
                                    backup.path.value(),
                                    restored.error().message
                                );
                            }
                        );
                    }
                    backups_ = listed.backups;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            )
        );
    }

    void DocumentStore::openBackup(
        int owner,
        Ids::SessionId const& sessionId,
        RemoteServer const& server,
        SharedData::DocumentBackup const& backup,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onOpened
    )
    {
        // A session that connects meanwhile does not restore it a second time.
        restoredBackups_.insert(backup.id.value());
        restoreBackup(owner, sessionId, server, backup, std::move(onOpened));
    }

    std::optional<Ids::DocumentId> DocumentStore::documentOfBackup(Ids::DocumentBackupId const& backupId) const
    {
        for (auto const& [id, document] : documents_)
        {
            auto const& restored = document->restoredFrom.value();
            if (restored && restored->id == backupId)
                return id;
        }
        return std::nullopt;
    }

    Nui::Observed<std::vector<SharedData::DocumentBackup>>& DocumentStore::backups()
    {
        return backups_;
    }

    void DocumentStore::refreshBackups()
    {
        Nui::RpcClient::callWithBackChannel(
            "DocumentBackups::list",
            lifetime_.guarded(
                [this](SharedData::ErrorOrSuccess<SharedData::DocumentBackupList> const& listed)
                {
                    if (!listed)
                        return Log::warn("DocumentStore: the local backups are not listed: {}", *listed.error);
                    backups_ = listed.backups;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            )
        );
    }

    void DocumentStore::removeBackup(
        Ids::DocumentBackupId const& backupId,
        std::function<void(std::optional<std::string> const& error)> onRemoved
    )
    {
        auto parameters = Nui::val::object();
        parameters.set("backupId", backupId.value());
        Nui::RpcClient::callWithBackChannel(
            "DocumentBackups::remove",
            lifetime_.guarded(
                [this, onRemoved = std::move(onRemoved)](SharedData::ErrorOrSuccess<> const& removed)
                {
                    refreshBackups();
                    onRemoved(removed.error);
                }
            ),
            parameters
        );
    }

    void DocumentStore::restoreBackup(
        int owner,
        Ids::SessionId const& sessionId,
        RemoteServer const& server,
        SharedData::DocumentBackup const& backup,
        std::function<void(std::expected<Ids::DocumentId, OpenFailure>)> onDone
    )
    {
        auto parameters = Nui::val::object();
        parameters.set("backupId", backup.id.value());
        parameters.set("sessionId", sessionId.value());
        requestOpen(
            "DocumentBackups::restore",
            std::move(parameters),
            RemoteOrigin{.sessionId = sessionId, .server = server, .path = backup.path},
            owner,
            [this, backup, onDone = std::move(onDone)](std::expected<Ids::DocumentId, OpenFailure> const& restored)
            {
                auto* const document = restored ? mutableDocument(*restored) : nullptr;
                if (document != nullptr)
                {
                    document->restoredFrom = RestoredBackup{.id = backup.id, .keptAt = backup.keptAt};
                    if (const auto mode = modeOfName(backup.mode); mode && canSwitchMode(document->id, *mode))
                        switchMode(document->id, *mode);
                    updateDirty(*document);
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
                onDone(restored);
            }
        );
    }

    void DocumentStore::save(
        Ids::DocumentId const& id,
        std::function<void(std::expected<void, SaveFailure>)> onSaved,
        SaveCheck check
    )
    {
        auto* const document = mutableDocument(id);
        auto* const model = document == nullptr ? nullptr : monacoModelOf(*document);
        if (model == nullptr)
            return onSaved(std::unexpected(SaveFailure{.message = "The document has no text to save"}));
        if (document->saveState.value() == SaveState::Reloading)
            return onSaved(std::unexpected(SaveFailure{.message = "The document is being reloaded"}));
        // A second save would stop the first, whose banner would then tell a failure of a save still on its way.
        if (document->saveState.value() == SaveState::Saving)
            return onSaved(std::unexpected(SaveFailure{.message = "The document is being saved"}));

        // The version goes with the text: edits made while the save is under way stay unsaved.
        const auto byteOrderMark = document->byteOrderMark.value();
        auto bytes = bytesOf(*document);
        if (!bytes)
        {
            showLinesLost(*document);
            return onSaved(std::unexpected(document->lastSaveFailure));
        }
        // The rebind goes first, RPCs keep their order.
        rebindDocument(*document);
        setSaveState(*document, SaveState::Saving);
        const auto version = model->version();
        auto parameters = parametersOf(id);
        parameters.set("data", Nui::base64Encode(*bytes));
        parameters.set("overwrite", check == SaveCheck::Overwrite);
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::save",
            lifetime_.guarded(
                [this, id, bytes = std::move(*bytes), byteOrderMark, version, model, onSaved = std::move(onSaved)](
                    Nui::val reply
                ) mutable
                {
                    auto* const saved = mutableDocument(id);
                    TEST_ONLY(if (saved != nullptr) saved->answeredSaves = saved->answeredSaves.value() + 1u;)
                    if (!succeeded(reply))
                    {
                        auto failure = saveFailureOf(reply);
                        if (saved != nullptr)
                        {
                            saved->lastSaveFailure = failure;
                            setSaveState(
                                *saved,
                                failure.failure == SharedData::DocumentSaveFailure::Conflict ? SaveState::Conflict
                                                                                             : SaveState::Failed
                            );
                            rebindAfterSave(*saved);
                            Nui::globalEventContext.executeActiveEventsImmediately();
                        }
                        onSaved(std::unexpected(std::move(failure)));
                        tellSaveFollower(id);
                        return tellIdle(id);
                    }
                    if (saved != nullptr)
                    {
                        setSaveState(*saved, SaveState::Idle);
                        rebindAfterSave(*saved);
                    }
                    // A document closed or given another model meanwhile keeps its own state.
                    if (saved != nullptr && monacoModelOf(*saved) == model)
                    {
                        saved->savedBytes = std::move(bytes);
                        saved->savedByteOrderMark = byteOrderMark;
                        // The backend removed its local copy with the save.
                        if (saved->restoredFrom.value())
                        {
                            saved->restoredFrom = std::nullopt;
                            refreshBackups();
                        }
                        model->markSaved(version);
                        updateDirty(*saved);
                        showSaved(*saved);
                    }
                    Nui::globalEventContext.executeActiveEventsImmediately();
                    onSaved({});
                    tellSaveFollower(id);
                    tellIdle(id);
                }
            ),
            parameters
        );
    }

    void DocumentStore::saveAs(
        Ids::DocumentId const& id,
        Origin target,
        ExistingFile existing,
        std::function<void(std::expected<void, SaveFailure>)> onSaved
    )
    {
        auto* const document = mutableDocument(id);
        auto* const model = document == nullptr ? nullptr : monacoModelOf(*document);
        if (model == nullptr || isRemote(document->origin) != isRemote(target))
            return onSaved(std::unexpected(SaveFailure{.message = "A document saves as a file on its own side"}));
        if (document->saveState.value() == SaveState::Reloading || document->saveState.value() == SaveState::Saving)
            return onSaved(std::unexpected(SaveFailure{.message = "The document is being saved or reloaded"}));
        const auto byteOrderMark = document->byteOrderMark.value();
        auto bytes = bytesOf(*document);
        if (!bytes)
        {
            showLinesLost(*document);
            return onSaved(std::unexpected(document->lastSaveFailure));
        }
        // The rebind goes first, RPCs keep their order.
        rebindDocument(*document);
        const auto stateBefore = document->saveState.value();
        setSaveState(*document, SaveState::Saving);
        const auto version = model->version();
        auto parameters = parametersOf(id);
        parameters.set("path", targetPathOf(target));
        parameters.set("data", Nui::base64Encode(*bytes));
        parameters.set("replace", existing == ExistingFile::Replace);
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::saveAs",
            lifetime_.guarded(
                [this,
                    id,
                    target = std::move(target),
                    bytes = std::move(*bytes),
                    byteOrderMark,
                    version,
                    model,
                    stateBefore,
                    onSaved = std::move(onSaved)](Nui::val reply) mutable
                {
                    auto* const saved = mutableDocument(id);
                    TEST_ONLY(if (saved != nullptr) saved->answeredSaves = saved->answeredSaves.value() + 1u;)
                    if (saved != nullptr)
                        rebindAfterSave(*saved);
                    if (!succeeded(reply))
                    {
                        if (saved != nullptr)
                        {
                            setSaveState(*saved, stateBefore);
                            if (reply.hasOwnProperty("unbound"))
                                showUnbound(*saved, reply["unbound"].as<std::string>());
                        }
                        Nui::globalEventContext.executeActiveEventsImmediately();
                        onSaved(std::unexpected(saveFailureOf(reply)));
                        tellSaveFollower(id);
                        return tellIdle(id);
                    }
                    // The file a link ends at, as the backend resolved it.
                    if (auto* const remote = std::get_if<RemoteOrigin>(&target); remote && reply.hasOwnProperty("path"))
                    {
                        if (auto resolved = Paths::RemotePath::make(reply["path"].as<std::string>()))
                            remote->savedTo = *std::move(resolved);
                    }
                    // A document closed or given another model meanwhile keeps its own state.
                    if (saved != nullptr && monacoModelOf(*saved) == model)
                        takeSaveAs(*saved, std::move(target), std::move(bytes), byteOrderMark, version);
                    Nui::globalEventContext.executeActiveEventsImmediately();
                    onSaved({});
                    tellSaveFollower(id);
                    tellIdle(id);
                }
            ),
            parameters
        );
    }

    void
    DocumentStore::takeSaveAs(Document& document, Origin target, std::string bytes, bool byteOrderMark, int version)
    {
        auto* const model = monacoModelOf(document);
        document.origin = std::move(target);
        document.readOnly.reset();
        setSaveState(document, SaveState::Idle);
        setLanguage(document.id, languageAfterSaveAs(document.language.value(), document.origin, model->text()));
        // The backend removed the local copy with the save.
        if (document.restoredFrom.value())
        {
            document.restoredFrom = std::nullopt;
            refreshBackups();
        }
        document.savedBytes = std::move(bytes);
        document.savedByteOrderMark = byteOrderMark;
        model->markSaved(version);
        updateDirty(document);
        showSaved(document);
        document.moves = document.moves.value() + 1u;
    }

    void
    DocumentStore::reload(Ids::DocumentId const& id, std::function<void(std::expected<void, OpenFailure>)> onReloaded)
    {
        auto* const document = mutableDocument(id);
        if (document == nullptr || monacoModelOf(*document) == nullptr ||
            document->saveState.value() != SaveState::Conflict)
        {
            return onReloaded(std::unexpected(OpenFailure{.message = "The document has no conflict to reload"}));
        }
        // Saves wait: one sent meanwhile would be marked saved with the text from before the reload.
        setSaveState(*document, SaveState::Reloading);
        Nui::globalEventContext.executeActiveEventsImmediately();
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::reload",
            lifetime_.guarded(
                [this, id, model = monacoModelOf(*document), onReloaded = std::move(onReloaded)](Nui::val reply)
                {
                    auto* const reloaded = mutableDocument(id);
                    // A document closed or given another model meanwhile keeps its own state.
                    if (reloaded == nullptr || monacoModelOf(*reloaded) != model)
                        return onReloaded({});
                    auto taken = succeeded(reply)
                        ? takeReload(*reloaded, reply)
                        : std::expected<void, OpenFailure>{std::unexpected(openFailureOf(reply))};
                    setSaveState(*reloaded, taken ? SaveState::Idle : SaveState::Conflict);
                    Nui::globalEventContext.executeActiveEventsImmediately();
                    onReloaded(std::move(taken));
                    tellSaveFollower(id);
                    tellIdle(id);
                }
            ),
            parametersOf(id)
        );
    }

    std::expected<void, OpenFailure> DocumentStore::takeReload(Document& document, Nui::val const& reply)
    {
        auto bytes = reply.hasOwnProperty("data") && reply["data"].isString()
            ? decodedBase64(reply["data"].as<std::string>())
            : std::nullopt;
        if (!bytes || !reply.hasOwnProperty("revision") || !reply["revision"].isString())
            return std::unexpected(OpenFailure{.message = "The answer holds no text"});
        const auto detection = TextDocument::detect(*bytes);
        if (document.rawText)
        {
            // Raw text shows any bytes.
            auto decoded = TextDocument::decodeEscaped(*bytes);
            document.detection = detection;
            document.byteOrderMark = decoded.byteOrderMark;
            document.savedByteOrderMark = decoded.byteOrderMark;
            document.lineEnding = detection.lineEnding.value_or(document.lineEnding.value());
            document.rawText->replaceSaved(TextDocument::splitLines(decoded.text), document.lineEnding.value());
        }
        else
        {
            if (detection.mode != TextDocument::DocumentMode::Text)
                return std::unexpected(OpenFailure{.failure = SharedData::DocumentOpenFailure::NotText});
            const auto split = TextDocument::splitByteOrderMark(*bytes);
            document.detection = detection;
            document.byteOrderMark = split.byteOrderMark;
            document.savedByteOrderMark = split.byteOrderMark;
            document.model->replaceSaved(
                std::string{split.text},
                detection.lineEnding.value_or(lineEndingOf(editorOptions_.value().defaultLineEnding))
            );
        }
        document.savedBytes = std::move(*bytes);
        // Reload takes the server's text over a restored local copy; the backend removes the copy as it adopts.
        const auto restored = document.restoredFrom.value().has_value();
        document.restoredFrom = std::nullopt;
        updateDirty(document);
        // Other bytes: the offsets of Hex's selection mean nothing on them.
        document.hexAnchor = std::nullopt;
        if (document.mode.value() == TextDocument::DocumentMode::Hex)
        {
            document.hexBytes = document.savedBytes;
            clampHexCursor(document);
            document.hexBytesChanges = document.hexBytesChanges.value() + 1u;
        }

        // Saves check against the reloaded file from now on. RPCs keep their order, so this comes before any save.
        auto parameters = parametersOf(document.id);
        parameters.set("revision", reply["revision"]);
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::adoptReload",
            lifetime_.guarded(
                [this, restored](Nui::val const& adopted)
                {
                    if (!succeeded(adopted))
                        Log::error(
                            "DocumentStore::adoptReload was refused, the next save will meet the conflict again"
                        );
                    if (restored)
                        refreshBackups();
                }
            ),
            parameters
        );
        return {};
    }

    void DocumentStore::setHexCursor(Ids::DocumentId const& id, std::size_t offset)
    {
        auto* const document = mutableDocument(id);
        if (document == nullptr)
            return;
        const auto shown = std::min(offset, lastHexOffset(*document));
        if (document->hexCursor.value() == shown && !document->hexAnchor.value())
            return;
        document->hexAnchor = std::nullopt;
        document->hexCursor = shown;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentStore::selectHexBytes(Ids::DocumentId const& id, std::size_t anchor, std::size_t cursor)
    {
        auto* const document = mutableDocument(id);
        if (document == nullptr || hexBytesOf(*document).empty())
            return;
        const auto last = lastHexOffset(*document);
        const auto shownAnchor = std::min(anchor, last);
        const auto shownCursor = std::min(cursor, last);
        if (document->hexCursor.value() == shownCursor && document->hexAnchor.value() == shownAnchor)
            return;
        document->hexAnchor = shownAnchor;
        document->hexCursor = shownCursor;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentStore::setLineEnding(Ids::DocumentId const& id, TextDocument::LineEnding lineEnding)
    {
        auto* const document = mutableDocument(id);
        if (document == nullptr || document->readOnly || document->lineEnding.value() == lineEnding)
            return;
        if (document->rawText)
        {
            // The ending of new lines changes no bytes.
            document->rawText->defaultEnding(lineEnding);
            document->lineEnding = lineEnding;
            Nui::globalEventContext.executeActiveEventsImmediately();
            return;
        }
        if (document->model)
            document->model->pushLineEnding(lineEnding);
    }

    void DocumentStore::setLanguage(Ids::DocumentId const& id, std::string const& language)
    {
        auto* const document = mutableDocument(id);
        auto* const model = document == nullptr ? nullptr : monacoModelOf(*document);
        if (model == nullptr || document->language.value() == language)
            return;
        document->language = language;
        model->setLanguage(language);
    }

    void DocumentStore::setByteOrderMark(Ids::DocumentId const& id, bool byteOrderMark)
    {
        auto* const document = mutableDocument(id);
        if (document == nullptr || document->readOnly || document->byteOrderMark.value() == byteOrderMark)
            return;
        document->byteOrderMark = byteOrderMark;
        updateDirty(*document);
    }

    void DocumentStore::updateDirty(Document& document)
    {
        auto const* const model = monacoModelOf(document);
        // Read-only documents have nothing to save, also after a switch of their mode changed line endings.
        const auto dirty = !document.readOnly &&
            (document.restoredFrom.value().has_value() || (model != nullptr && model->dirty()) ||
                document.byteOrderMark.value() != document.savedByteOrderMark);
        if (dirty == document.dirty.value())
            return;
        document.dirty = dirty;
        // Back at the saved text, a failed save has nothing left to retry. A conflict stays: the file still differs,
        // and Reload is still an answer. Lost line endings stay too: no later save can succeed.
        if (!dirty && document.saveState.value() == SaveState::Failed && !linesLost(document))
            setSaveState(document, SaveState::Idle);
        openDocuments_.setUnsaved(document.id, dirty);
    }

    void DocumentStore::showSaved(Document& document)
    {
        const auto shownSave = ++document.savesShown;
        document.savedAt = std::chrono::system_clock::now();
        document.justSaved = true;
        Nui::val::global("setTimeout")(
            Nui::bind(lifetime_.guarded(
                [this, id = document.id, shownSave]()
                {
                    // A later save shows itself for its own moment.
                    auto* const shown = mutableDocument(id);
                    if (shown == nullptr || shown->savesShown != shownSave)
                        return;
                    shown->justSaved = false;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            )),
            Nui::val{justSavedMilliseconds}
        );
    }

    void DocumentStore::close(Ids::DocumentId const& id)
    {
        openDocuments_.remove(id);
        documents_.erase(id);
        TEST_ONLY(documentCount_ = documents_.size();)
        closeInBackend(id);
        tellIdle(id);
    }

    void DocumentStore::closeDocumentsOf(int owner)
    {
        std::erase_if(
            pendingOpens_,
            [owner](auto const& pending)
            {
                return pending.second == owner;
            }
        );
        for (auto const& id : openDocuments_.documentsOf(owner))
            close(id);
        bindings_.erase(owner);
    }

    void DocumentStore::setConnection(int owner, Connection connection)
    {
        bindings_.erase(owner);
        for (auto const& id : openDocuments_.documentsOf(owner))
        {
            auto* const document = mutableDocument(id);
            if (document != nullptr && isRemote(document->origin))
                showConnection(*document, connection);
        }
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentStore::rebind(int owner, Ids::SessionId const& sessionId, RemoteServer const& server)
    {
        bindings_.insert_or_assign(owner, SlotBinding{.sessionId = sessionId, .server = server});
        for (auto const& id : openDocuments_.documentsOf(owner))
        {
            if (auto* const document = mutableDocument(id))
                rebindDocument(*document);
        }
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentStore::showConnection(Document& document, Connection connection)
    {
        if (connection != Connection::Refused)
            document.refusal.reset();
        if (document.connection.value() != connection || connection == Connection::Refused)
            document.connection = connection;
    }

    void DocumentStore::rebindAfterSave(Document& document)
    {
        // A refused one tries again with the next save, not twice for this one.
        if (document.connection.value() != Connection::Refused)
            rebindDocument(document);
    }

    void DocumentStore::rebindDocument(Document& document)
    {
        auto const* const remote = std::get_if<RemoteOrigin>(&document.origin);
        const auto owner = openDocuments_.ownerOf(document.id);
        const auto binding = owner ? bindings_.find(*owner) : bindings_.end();
        if (remote == nullptr || binding == bindings_.end())
            return;
        if (remote->server != binding->second.server)
            return showConnection(document, Connection::NotConnected);
        if (remote->sessionId == binding->second.sessionId)
            return showConnection(document, Connection::Connected);
        // The save's outcome is what the new session has to expect, its answer binds the document.
        if (document.saveState.value() == SaveState::Saving || rebinding_.contains(document.id))
            return;
        rebinding_.insert(document.id);
        const auto sessionId = binding->second.sessionId;
        auto parameters = parametersOf(document.id);
        parameters.set("sessionId", sessionId.value());
        Nui::RpcClient::callWithBackChannel(
            "DocumentStore::rebind",
            lifetime_.guarded(
                [this, id = document.id, owner = *owner, sessionId](Nui::val const& reply)
                {
                    rebinding_.erase(id);
                    auto* const rebound = mutableDocument(id);
                    auto* const origin = rebound == nullptr ? nullptr : std::get_if<RemoteOrigin>(&rebound->origin);
                    const auto current = bindings_.find(owner);
                    // The slot lost its connection again, or connected anew, meanwhile: the answer is out of date.
                    if (origin == nullptr || current == bindings_.end() || current->second.sessionId != sessionId)
                        return;
                    if (succeeded(reply))
                    {
                        origin->sessionId = sessionId;
                        showConnection(*rebound, Connection::Connected);
                    }
                    else
                    {
                        Log::error("DocumentStore::rebind failed: {}", errorOf(reply));
                        rebound->refusal = enumeratorOf<SharedData::DocumentOpenFailure>(reply, "failure");
                        showConnection(*rebound, Connection::Refused);
                    }
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            ),
            parameters
        );
    }

    void DocumentStore::showUnbound(Document& document, std::string const& reason)
    {
        auto* const remote = std::get_if<RemoteOrigin>(&document.origin);
        if (remote == nullptr)
            return;
        Log::error("DocumentStore::saveAs left the document unbound: {}", reason);
        // No session of its own: the next save binds it again.
        remote->sessionId = Ids::SessionId{};
        document.refusal = SharedData::DocumentOpenFailure::Overlaps;
        showConnection(document, Connection::Refused);
    }

    Document const* DocumentStore::find(Ids::DocumentId const& id) const
    {
        const auto document = documents_.find(id);
        if (document == documents_.end())
            return nullptr;
        return document->second.get();
    }

    bool DocumentStore::othersHold(Ids::DocumentId const& id, Origin const& origin) const
    {
        return std::ranges::any_of(
            documents_,
            [&id, &origin](auto const& entry)
            {
                return entry.first != id && sameFile(entry.second->origin, origin);
            }
        );
    }

    Document* DocumentStore::mutableDocument(Ids::DocumentId const& id)
    {
        const auto document = documents_.find(id);
        if (document == documents_.end())
            return nullptr;
        return document->second.get();
    }

    MonacoModel* monacoModelOf(Document& document)
    {
        if (document.rawText)
            return &document.rawText->model();
        return document.model.get();
    }

    MonacoModel const* monacoModelOf(Document const& document)
    {
        if (document.rawText)
            return &document.rawText->model();
        return document.model.get();
    }

    std::optional<TextDocument::HexRange> hexSelectionOf(Document const& document)
    {
        return TextDocument::hexSelection(
            document.hexAnchor.value(), document.hexCursor.value(), hexBytesOf(document).size()
        );
    }

    std::string_view hexBytesOf(Document const& document)
    {
        if (document.readOnly || monacoModelOf(document) == nullptr)
            return document.savedBytes;
        return document.hexBytes;
    }

    TextDocument::OpenDocuments const& DocumentStore::openDocuments() const
    {
        return openDocuments_;
    }

    void DocumentStore::editorOptions(Persistence::EditorOptions const& options)
    {
        if (nlohmann::json(options) == nlohmann::json(editorOptions_.value()))
            return;
        editorOptions_ = options;
    }

    Nui::Observed<Persistence::EditorOptions>& DocumentStore::editorOptions()
    {
        return editorOptions_;
    }

#ifdef NUI_SFTP_TEST_INJECTIONS
    Nui::Observed<std::size_t> const& DocumentStore::documentCount() const
    {
        return documentCount_;
    }
#endif
}
