#include <backend/documents/remote_documents.hpp>
#include <log/log.hpp>
#include <remote_io/remote_file_system_helpers.hpp>
#include <utility/enum_string_convert.hpp>
#include <utility/localized_message.hpp>

#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>

#include <algorithm>
#include <ranges>
#include <utility>
#include <vector>

namespace Documents
{
    namespace
    {
        using SharedData::DocumentOpenFailure;
        using SharedData::DocumentSaveFailure;

        OpenError openErrorOf(RemoteIo::RemoteError const& error)
        {
            return {
                .failure = RemoteIo::isMissing(error) ? DocumentOpenFailure::NotFound : DocumentOpenFailure::ReadFailed,
                .message = error.toString(),
            };
        }

        std::unexpected<OpenError> notConnected()
        {
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::NotConnected});
        }

        std::unexpected<OpenError> stillSaving(Paths::RemotePath const& path)
        {
            return std::unexpected(
                OpenError{
                    .failure = DocumentOpenFailure::StillSaving,
                    .message = Utility::localizedMessage("backend.fileTracking.stillSaving", path.value()),
                }
            );
        }

        std::unexpected<SaveError> saveRefused(DocumentSaveFailure failure, std::string message = {})
        {
            return std::unexpected(SaveError{.failure = failure, .message = std::move(message)});
        }

        /**
         * @brief A save whose upload failed, with why: the server's message, else the reason's name.
         */
        SaveError failedSave(std::optional<FileTracking::UploadFailureInfo> const& failure)
        {
            if (!failure)
                return {.failure = DocumentSaveFailure::WriteFailed};
            return {
                .failure = DocumentSaveFailure::WriteFailed,
                .message = failure->detail.value_or(Utility::enumToString(failure->reason)),
                .uploadFailure = failure->reason,
                .operationError = failure->operationError,
            };
        }
    }

    std::optional<SharedData::DocumentReadOnlyReason> remoteReadOnlyReasonOf(SharedData::DirectoryEntry const& file)
    {
        if (file.permissions != std::filesystem::perms::unknown &&
            (file.permissions & std::filesystem::perms::owner_write) == std::filesystem::perms::none)
            return SharedData::DocumentReadOnlyReason::WriteProtected;
        return std::nullopt;
    }

    /**
     * @brief An open on its way, from step to step.
     */
    struct RemoteDocuments::Opening
    {
        Ids::SessionId sessionId;
        Paths::RemotePath path;
        OnOpened onOpened;
        std::uintmax_t sizeLimit;
    };

    struct RemoteDocuments::RemoteRead
    {
        SharedData::DirectoryEntry file;
        std::string bytes;
    };

    namespace
    {
        /**
         * @brief Examines and reads @p path, on the processing thread: refused unless a regular file, or one of a
         *        type the server does not tell, within @p sizeLimit.
         */
        std::expected<RemoteDocuments::RemoteRead, OpenError>
        readInStrand(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path, std::uintmax_t sizeLimit)
        {
            auto file = fileSystem.inStrand(RemoteIo::Lstat{.path = path});
            if (!file)
                return std::unexpected(openErrorOf(file.error()));
            if (file->type != SharedData::FileType::Regular && file->type != SharedData::FileType::Unknown)
                return std::unexpected(OpenError{.failure = DocumentOpenFailure::NotAFile});
            if (file->size > sizeLimit)
                return std::unexpected(OpenError{.failure = DocumentOpenFailure::TooLarge, .size = file->size});
            // One byte more than the limit tells a file that grew past it since.
            auto bytes = fileSystem.inStrand(RemoteIo::ReadFile{.path = path, .maximumSize = sizeLimit + 1u});
            if (!bytes)
                return std::unexpected(openErrorOf(bytes.error()));
            if (bytes->size() <= sizeLimit)
                return RemoteDocuments::RemoteRead{.file = *std::move(file), .bytes = *std::move(bytes)};
            // It grew since: its size now, not what the read stopped at.
            const auto grown = fileSystem.inStrand(RemoteIo::Lstat{.path = path});
            if (!grown)
                return std::unexpected(openErrorOf(grown.error()));
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::TooLarge, .size = grown->size});
        }
    }

    namespace
    {
        /**
         * @brief The file a Save as replaces, a link's target, nothing when no file is there.
         */
        struct SaveAsLook
        {
            Paths::RemotePath path;
            std::optional<SharedData::DirectoryEntry> file;
        };

        std::unexpected<SaveError> lookFailed(RemoteIo::RemoteError const& error)
        {
            return saveRefused(DocumentSaveFailure::WriteFailed, error.toString());
        }

        /**
         * @brief Checks the file @p file at @p target a Save as would replace: refused unless @p existing says
         *        Replace, as is anything but a file and a write-protected file.
         */
        std::expected<SaveAsLook, SaveError>
        checkedLook(Paths::RemotePath target, RemoteIo::FileInformation file, ExistingFile existing)
        {
            if (file.type != SharedData::FileType::Regular && file.type != SharedData::FileType::Unknown)
                return saveRefused(DocumentSaveFailure::NotAFile);
            if (existing == ExistingFile::Refuse)
                return saveRefused(DocumentSaveFailure::TargetExists);
            if (remoteReadOnlyReasonOf(file))
                return saveRefused(DocumentSaveFailure::ReadOnly);
            return SaveAsLook{.path = std::move(target), .file = std::move(file)};
        }

        /**
         * @brief Looks at @p path, where nothing was found to replace, for a link whose chain ends at a missing file:
         *        a Save as writes there, as a local one does. MLST and SIZE over FTP find nothing at such a link, its
         *        listing shows it.
         */
        std::expected<SaveAsLook, SaveError>
        lookAtNothing(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path, ExistingFile existing)
        {
            auto link = fileSystem.inStrand(RemoteIo::ReadLinkDeep{.path = path});
            if (!link && link.error().kind == RemoteIo::RemoteErrorKind::Unsupported)
                return SaveAsLook{.path = path, .file = std::nullopt};
            if (!link)
                return lookFailed(link.error());
            if (!link->targetInfo)
                return SaveAsLook{.path = std::move(link->linkTarget), .file = std::nullopt};
            return checkedLook(std::move(link->linkTarget), *std::move(link->targetInfo), existing);
        }

        /**
         * @brief Looks at @p path for a Save as, on the processing thread, see checkedLook(). A path the server
         *        resolves is resolved also when the probe told no link: MLST and SIZE over FTP follow links.
         */
        std::expected<SaveAsLook, SaveError>
        lookInStrand(RemoteIo::IRemoteFileSystem& fileSystem, Paths::RemotePath const& path, ExistingFile existing)
        {
            auto found = RemoteIo::probeEntryInStrand(fileSystem, path);
            if (!found && RemoteIo::isMissing(found.error()))
                return lookAtNothing(fileSystem, path, existing);
            if (!found)
                return lookFailed(found.error());
            if (!fileSystem.capabilities().canonicalPath)
                return checkedLook(path, *std::move(found), existing);
            auto target = path;
            auto resolved = fileSystem.inStrand(RemoteIo::CanonicalPath{.path = path})
                                .and_then(
                                    [&fileSystem, &target](Paths::RemotePath resolvedPath)
                                    {
                                        target = std::move(resolvedPath);
                                        return fileSystem.inStrand(RemoteIo::Lstat{.path = target});
                                    }
                                );
            if (!resolved && RemoteIo::isMissing(resolved.error()))
                return lookAtNothing(fileSystem, path, existing);
            if (!resolved)
                return lookFailed(resolved.error());
            return checkedLook(std::move(target), *std::move(resolved), existing);
        }
    }

    RemoteDocuments::RemoteDocuments(
        boost::asio::strand<boost::asio::any_io_executor> strand,
        std::uintmax_t sizeLimit,
        FindRemoteSide findSide,
        OnSaveProgress onSaveProgress,
        std::chrono::milliseconds savingWait
    )
        : strand_{std::move(strand)}
        , sizeLimit_{sizeLimit}
        , findSide_{std::move(findSide)}
        , onSaveProgress_{std::move(onSaveProgress)}
        , savingWait_{savingWait}
    {}

    void RemoteDocuments::sizeLimit(std::uintmax_t limit)
    {
        sizeLimit_ = limit;
    }

    template <typename ResultT, typename FunctionT>
    auto RemoteDocuments::onStrand(FunctionT function)
    {
        return [weak = weak_from_this(), strand = strand_, function = std::move(function)](ResultT result) mutable
        {
            boost::asio::post(
                strand,
                [weak = std::move(weak), function = std::move(function), result = std::move(result)]() mutable
                {
                    if (const auto self = weak.lock())
                        function(*self, std::move(result));
                }
            );
        };
    }

    template <typename FunctionT>
    void RemoteDocuments::readRemote(
        RemoteSide const& side,
        Paths::RemotePath path,
        std::uintmax_t sizeLimit,
        FunctionT then
    )
    {
        side.fileSystem->perform(
            [fileSystem = std::weak_ptr{side.fileSystem},
                path = std::move(path),
                sizeLimit]() -> std::expected<RemoteRead, OpenError>
            {
                const auto locked = fileSystem.lock();
                if (!locked)
                    return notConnected();
                return readInStrand(*locked, path, sizeLimit);
            },
            onStrand<std::expected<RemoteRead, OpenError>>(std::move(then))
        );
    }

    void RemoteDocuments::open(
        Ids::SessionId const& sessionId,
        Paths::RemotePath const& path,
        OnOpened onOpened,
        std::optional<std::uintmax_t> sizeLimit
    )
    {
        auto opening = std::make_shared<Opening>(Opening{
            .sessionId = sessionId,
            .path = path,
            .onOpened = std::move(onOpened),
            .sizeLimit = std::min(sizeLimit_, sizeLimit.value_or(sizeLimit_)),
        });
        const auto side = findSide_(sessionId);
        if (!side)
            return opening->onOpened(notConnected());
        // A server that cannot resolve links shows a link as one, which the type check refuses.
        if (!side->fileSystem->capabilities().canonicalPath)
            return waitForSaves(std::move(opening));
        side->fileSystem->later(
            RemoteIo::CanonicalPath{.path = path},
            onStrand<RemoteIo::OperationResult<RemoteIo::CanonicalPath>>(
                [opening](RemoteDocuments& self, RemoteIo::OperationResult<RemoteIo::CanonicalPath> resolved)
                {
                    if (!resolved)
                        return opening->onOpened(std::unexpected(openErrorOf(resolved.error())));
                    opening->path = *std::move(resolved);
                    self.waitForSaves(opening);
                }
            )
        );
    }

    void RemoteDocuments::waitForSaves(std::shared_ptr<Opening> opening)
    {
        const auto side = findSide_(opening->sessionId);
        if (!side)
            return opening->onOpened(notConnected());
        if (!side->tracker->isSavingTo(opening->path))
            return read(std::move(opening));
        Log::info("DocumentStore: '{}' is still being saved, the open waits", opening->path.value());
        const auto timer = std::make_shared<boost::asio::steady_timer>(strand_, savingWait_);
        const auto waited = std::make_shared<bool>(false);
        side->tracker->whenSavedTo(
            opening->path,
            [weak = weak_from_this(), opening, timer, waited]()
            {
                const auto self = weak.lock();
                if (!self || std::exchange(*waited, true))
                    return;
                timer->cancel();
                self->read(opening);
            }
        );
        timer->async_wait(
            [opening, timer, waited](boost::system::error_code const&)
            {
                if (std::exchange(*waited, true))
                    return;
                opening->onOpened(stillSaving(opening->path));
            }
        );
    }

    void RemoteDocuments::read(std::shared_ptr<Opening> opening)
    {
        const auto side = findSide_(opening->sessionId);
        if (!side)
            return opening->onOpened(notConnected());
        readRemote(
            *side,
            opening->path,
            opening->sizeLimit,
            [opening](RemoteDocuments& self, std::expected<RemoteRead, OpenError> read)
            {
                if (!read)
                    return opening->onOpened(std::unexpected(std::move(read.error())));
                self.finishOpen(opening, *std::move(read));
            }
        );
    }

    void RemoteDocuments::finishOpen(std::shared_ptr<Opening> opening, RemoteRead read)
    {
        const auto side = findSide_(opening->sessionId);
        if (!side)
            return opening->onOpened(notConnected());
        if (side->tracker->isSavingTo(opening->path))
            return opening->onOpened(stillSaving(opening->path));
        const bool unchecked =
            read.file.type == SharedData::FileType::Unknown || !side->fileSystem->capabilities().probeEntries;
        const auto id = Ids::generateDocumentId();
        Entry entry{
            .sessionId = opening->sessionId,
            .path = opening->path,
            .expected = unchecked
                ? std::nullopt
                : std::optional{FileTracking::ExpectedDestination{.file = FileTracking::serverStateOf(read.file)}},
            .readOnly = remoteReadOnlyReasonOf(read.file),
        };
        if (const auto registered = registerWith(id, entry, *side->tracker); !registered)
            return opening->onOpened(
                std::unexpected(OpenError{.failure = DocumentOpenFailure::Overlaps, .message = registered.error()})
            );
        Log::info("DocumentStore: opened '{}' as {}", opening->path.value(), id.value());
        const auto readOnly = entry.readOnly;
        entries_.emplace(id, std::move(entry));
        opening->onOpened(
            OpenedRemoteDocument{
                .document = {.id = id, .bytes = std::move(read.bytes), .readOnly = readOnly},
                .path = opening->path,
                .unchecked = unchecked,
            }
        );
    }

    std::expected<void, std::string>
    RemoteDocuments::registerWith(Ids::DocumentId const& id, Entry& entry, FileTracking::Tracker& tracker)
    {
        return tracker.registerDocument(
            id,
            entry.path,
            entry.expected,
            [weak = weak_from_this(), id](FileTracking::DocumentSave const& save)
            {
                if (const auto self = weak.lock())
                    self->onSave(id, save);
            },
            [weak = weak_from_this(), id](FileTracking::DocumentSaveProgress const& progress)
            {
                if (const auto self = weak.lock(); self && self->onSaveProgress_)
                    self->onSaveProgress_(id, progress);
            }
        );
    }

    void RemoteDocuments::onSave(Ids::DocumentId const& id, FileTracking::DocumentSave const& save)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return;
        auto& entry = found->second;
        auto waiting = entry.saves.extract(save.save);
        if (waiting.empty())
            return;
        auto& onSaved = waiting.mapped();
        switch (save.outcome)
        {
            case FileTracking::DocumentSaveOutcome::Saved:
                if (entry.expected && save.serverState)
                    entry.expected = FileTracking::ExpectedDestination{.file = save.serverState};
                return onSaved({});
            case FileTracking::DocumentSaveOutcome::Conflict:
                return onSaved(saveRefused(DocumentSaveFailure::Conflict));
            case FileTracking::DocumentSaveOutcome::Failed:
                return onSaved(std::unexpected(failedSave(save.failure)));
            case FileTracking::DocumentSaveOutcome::Stopped:
                return onSaved(saveRefused(DocumentSaveFailure::Stopped));
        }
    }

    std::optional<RemoteSide> RemoteDocuments::sideOf(Entry const& entry) const
    {
        return entry.sessionId ? findSide_(*entry.sessionId) : std::nullopt;
    }

    void RemoteDocuments::save(Ids::DocumentId const& id, std::string bytes, SaveCheck check, OnSaved onSaved)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return onSaved(saveRefused(DocumentSaveFailure::UnknownDocument));
        auto& entry = found->second;
        if (entry.readOnly)
            return onSaved(saveRefused(DocumentSaveFailure::ReadOnly));
        const auto side = sideOf(entry);
        if (!side)
            return onSaved(saveRefused(DocumentSaveFailure::NotConnected));
        entry.pendingReload.reset();
        const auto content = std::make_shared<std::string const>(std::move(bytes));
        const auto trackerCheck = check == SaveCheck::Overwrite ? FileTracking::DocumentSaveCheck::Overwrite
                                                                : FileTracking::DocumentSaveCheck::Unchanged;
        const auto saved = side->tracker->saveDocument(id, content, trackerCheck);
        if (!saved)
            return onSaved(saveRefused(DocumentSaveFailure::WriteFailed, saved.error()));
        entry.saves.emplace(*saved, std::move(onSaved));
    }

    void RemoteDocuments::saveAs(
        Ids::DocumentId const& id,
        Paths::RemotePath const& path,
        std::string bytes,
        ExistingFile existing,
        OnSavedAs onSaved
    )
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return onSaved(saveRefused(DocumentSaveFailure::UnknownDocument));
        const auto side = sideOf(found->second);
        if (!side)
            return onSaved(saveRefused(DocumentSaveFailure::NotConnected));
        // A document saved unchecked has a server that cannot tell, also of the new file.
        const auto unchecked = !found->second.expected.has_value();
        side->fileSystem->perform(
            [fileSystem = std::weak_ptr{side->fileSystem}, path, existing]() -> std::expected<SaveAsLook, SaveError>
            {
                const auto locked = fileSystem.lock();
                if (!locked)
                    return saveRefused(DocumentSaveFailure::NotConnected);
                return lookInStrand(*locked, path, existing);
            },
            onStrand<std::expected<SaveAsLook, SaveError>>(
                [id,
                    unchecked,
                    content = std::make_shared<std::string const>(std::move(bytes)),
                    onSaved =
                        std::move(onSaved)](RemoteDocuments& self, std::expected<SaveAsLook, SaveError> look) mutable
                {
                    if (!look)
                        return onSaved(std::unexpected(std::move(look.error())));
                    auto expected = unchecked || (look->file && look->file->type == SharedData::FileType::Unknown)
                        ? std::nullopt
                        : std::optional{FileTracking::ExpectedDestination{
                              .file =
                                  look->file ? std::optional{FileTracking::serverStateOf(*look->file)} : std::nullopt
                          }};
                    self.moveAndSave(
                        id,
                        SaveAsTarget{.path = std::move(look->path), .expected = std::move(expected)},
                        std::move(content),
                        std::move(onSaved)
                    );
                }
            )
        );
    }

    void RemoteDocuments::moveAndSave(
        Ids::DocumentId const& id,
        SaveAsTarget target,
        std::shared_ptr<std::string const> content,
        OnSavedAs onSaved
    )
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return onSaved(saveRefused(DocumentSaveFailure::UnknownDocument));
        auto& entry = found->second;
        const auto side = sideOf(entry);
        if (!side)
            return onSaved(saveRefused(DocumentSaveFailure::NotConnected));
        stopSaves(entry);
        auto former = FormerFile{.path = entry.path, .expected = entry.expected};
        side->tracker->unregisterDocument(id);
        entry.path = target.path;
        entry.expected = target.expected;
        entry.pendingReload.reset();
        if (const auto registered = registerWith(id, entry, *side->tracker); !registered)
        {
            return moveBackAfter(
                id,
                std::move(former),
                SaveError{.failure = DocumentSaveFailure::WriteFailed, .message = registered.error()},
                onSaved
            );
        }
        const auto saved =
            side->tracker->saveDocument(id, std::move(content), FileTracking::DocumentSaveCheck::Unchanged);
        if (!saved)
        {
            return moveBackAfter(
                id,
                std::move(former),
                SaveError{.failure = DocumentSaveFailure::WriteFailed, .message = saved.error()},
                onSaved
            );
        }
        Log::info("DocumentStore: {} saves as '{}'", id.value(), target.path.value());
        entry.saves.emplace(
            *saved,
            [weak = weak_from_this(),
                id,
                path = std::move(target.path),
                former = std::move(former),
                onSaved = std::move(onSaved)](std::expected<void, SaveError> result) mutable
            {
                if (result)
                    return onSaved(std::move(path));
                const auto self = weak.lock();
                if (!self)
                    return onSaved(std::unexpected(std::move(result.error())));
                // Not within the tracker's call that told the outcome, before anything that comes later.
                boost::asio::post(
                    self->strand_,
                    [weak,
                        id,
                        former = std::move(former),
                        error = std::move(result.error()),
                        onSaved = std::move(onSaved)]() mutable
                    {
                        const auto self = weak.lock();
                        if (!self)
                            return onSaved(std::unexpected(std::move(error)));
                        self->moveBackAfter(id, std::move(former), std::move(error), onSaved);
                    }
                );
            }
        );
    }

    std::expected<void, std::string> RemoteDocuments::moveBack(Ids::DocumentId const& id, FormerFile former)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return {};
        auto& entry = found->second;
        const auto side = sideOf(entry);
        if (side)
            side->tracker->unregisterDocument(id);
        entry.path = std::move(former.path);
        entry.expected = std::move(former.expected);
        Log::info("DocumentStore: {} stays at '{}'", id.value(), entry.path.value());
        if (!side)
            return {};
        auto registered = registerWith(id, entry, *side->tracker);
        if (!registered)
            entry.sessionId.reset();
        return registered;
    }

    void RemoteDocuments::moveBackAfter(
        Ids::DocumentId const& id,
        FormerFile former,
        SaveError error,
        OnSavedAs const& onSaved
    )
    {
        if (auto back = moveBack(id, std::move(former)); !back)
            error.unbound = std::move(back.error());
        onSaved(std::unexpected(std::move(error)));
    }

    void RemoteDocuments::reload(Ids::DocumentId const& id, OnReloaded onReloaded)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return onReloaded(std::unexpected(OpenError{.failure = DocumentOpenFailure::UnknownDocument}));
        const auto side = sideOf(found->second);
        if (!side)
            return onReloaded(notConnected());
        readRemote(
            *side,
            found->second.path,
            sizeLimit_,
            [id, onReloaded = std::move(onReloaded)](
                RemoteDocuments& self, std::expected<RemoteRead, OpenError> read
            ) mutable
            {
                const auto found = self.entries_.find(id);
                if (found == self.entries_.end())
                    return onReloaded(std::unexpected(OpenError{.failure = DocumentOpenFailure::UnknownDocument}));
                if (!read)
                    return onReloaded(std::unexpected(std::move(read.error())));
                auto revision = Ids::generateId().value();
                found->second.pendingReload = PendingReload{
                    .revision = revision,
                    .state = {.file = FileTracking::serverStateOf(read->file)},
                };
                onReloaded(ReloadedDocument{.bytes = std::move(read->bytes), .revision = std::move(revision)});
            }
        );
    }

    bool RemoteDocuments::adoptReload(Ids::DocumentId const& id, std::string const& revision)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return false;
        auto& entry = found->second;
        if (!entry.pendingReload || entry.pendingReload->revision != revision)
            return false;
        auto state = std::exchange(entry.pendingReload, std::nullopt)->state;
        if (!entry.expected)
            return true;
        entry.expected = state;
        if (const auto side = sideOf(entry))
            side->tracker->expectDocument(id, std::move(state));
        return true;
    }

    bool RemoteDocuments::contains(Ids::DocumentId const& id) const
    {
        return entries_.contains(id);
    }

    bool RemoteDocuments::close(Ids::DocumentId const& id)
    {
        auto node = entries_.extract(id);
        if (node.empty())
            return false;
        if (const auto side = sideOf(node.mapped()))
            side->tracker->unregisterDocument(id);
        stopSaves(node.mapped());
        Log::info("DocumentStore: closed {}", id.value());
        return true;
    }

    void RemoteDocuments::stopSaves(Entry& entry)
    {
        for (auto& onSaved : std::views::values(std::exchange(entry.saves, {})))
            onSaved(saveRefused(DocumentSaveFailure::Stopped));
    }

    void RemoteDocuments::reset()
    {
        for (auto const& id : std::views::keys(entries_) | std::ranges::to<std::vector>())
            close(id);
    }

    void RemoteDocuments::unbindSession(Ids::SessionId const& sessionId)
    {
        for (auto& entry : std::views::values(entries_))
            if (entry.sessionId == sessionId)
                entry.sessionId.reset();
    }

    std::expected<void, OpenError> RemoteDocuments::rebind(Ids::DocumentId const& id, Ids::SessionId const& sessionId)
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::UnknownDocument});
        auto& entry = found->second;
        if (entry.sessionId == sessionId)
            return {};
        const auto bound = sideOf(entry);
        // The save's outcome is what the new session has to expect.
        if (bound && !entry.saves.empty())
            return stillSaving(entry.path);
        if (bound)
            bound->tracker->unregisterDocument(id);
        stopSaves(entry);
        entry.sessionId.reset();
        const auto side = findSide_(sessionId);
        if (!side)
            return notConnected();
        if (side->tracker->isSavingTo(entry.path))
            return stillSaving(entry.path);
        if (const auto registered = registerWith(id, entry, *side->tracker); !registered)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::Overlaps, .message = registered.error()});
        entry.sessionId = sessionId;
        Log::info("DocumentStore: {} is bound to session {}", id.value(), sessionId.value());
        return {};
    }

    std::optional<RemoteDocuments::SaveTarget> RemoteDocuments::saveTargetOf(Ids::DocumentId const& id) const
    {
        const auto found = entries_.find(id);
        if (found == entries_.end())
            return std::nullopt;
        return SaveTarget{
            .path = found->second.path, .expected = found->second.expected, .backup = found->second.backup
        };
    }

    std::expected<Ids::DocumentId, OpenError> RemoteDocuments::adoptBackup(
        Ids::SessionId const& sessionId,
        Paths::RemotePath const& path,
        std::optional<FileTracking::ExpectedDestination> expected,
        Ids::DocumentBackupId const& backup
    )
    {
        const auto restored = std::ranges::any_of(
            std::views::values(entries_),
            [&backup](Entry const& entry)
            {
                return entry.backup == backup;
            }
        );
        if (restored)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::Overlaps});
        const auto side = findSide_(sessionId);
        if (!side)
            return notConnected();
        if (side->tracker->isSavingTo(path))
            return stillSaving(path);
        const auto id = Ids::generateDocumentId();
        Entry entry{.sessionId = sessionId, .path = path, .expected = std::move(expected), .backup = backup};
        if (const auto registered = registerWith(id, entry, *side->tracker); !registered)
            return std::unexpected(OpenError{.failure = DocumentOpenFailure::Overlaps, .message = registered.error()});
        Log::info("DocumentStore: restored '{}' as {} from backup {}", path.value(), id.value(), backup.value());
        entries_.emplace(id, std::move(entry));
        return id;
    }

    void RemoteDocuments::replaceBackup(Ids::DocumentId const& id, Ids::DocumentBackupId const& backup)
    {
        if (const auto found = entries_.find(id); found != entries_.end())
            found->second.backup = backup;
    }

    void RemoteDocuments::forgetBackup(Ids::DocumentBackupId const& backup)
    {
        for (auto& entry : std::views::values(entries_))
            if (entry.backup == backup)
                entry.backup.reset();
    }
}
