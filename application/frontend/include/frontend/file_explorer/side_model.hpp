#pragma once

#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/file_property_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/file_explorer/name_rejection.hpp>
#include <frontend/file_explorer/overwrite_decisions.hpp>
#include <frontend/file_explorer/side_model_snapshot.hpp>
#include <frontend/file_explorer/side_origin.hpp>
#include <frontend/file_explorer/side_paths.hpp>
#include <frontend/terminal/file_engine.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/session_components/operation_queue.hpp>
#include <persistence/state_holder.hpp>
#include <shared_data/opener_capabilities.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>
#include <log/log.hpp>

#include <nui-file-explorer/side_model_interface.hpp>
#include <nui-file-explorer/favorites_provider_interface.hpp>
#include <nui-file-explorer/context_menu_item.hpp>
#include <paths/paths.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <expected>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// Incomplete class, provides base functionality
class SideModel
    : public NuiFileExplorer::ISideModel
    , public NuiFileExplorer::IFavoritesProvider
{
  public:
    SideModel(
        Persistence::UiOptions uiOptions,
        ConfirmDialog* confirmDialog,
        InputDialog* inputDialog,
        FilePropertyDialog* filePropertyDialog,
        ArchiveTransferDialog* archiveTransferDialog
    )
        : uiOptions_{std::move(uiOptions)}
        , confirmDialog_{confirmDialog}
        , inputDialog_{inputDialog}
        , filePropertyDialog_{filePropertyDialog}
        , archiveTransferDialog_{archiveTransferDialog}
    {}
    ~SideModel() override = default;
    SideModel(const SideModel&) = delete;
    SideModel& operator=(const SideModel&) = delete;
    SideModel(SideModel&&) = default;
    SideModel& operator=(SideModel&&) = default;

    /**
     * @brief Which machine this side shows.
     */
    virtual SideOrigin origin() const = 0;

    NuiFileExplorer::SideKind kind() const override
    {
        return sideKindOf(origin());
    }

    void operationQueue(OperationQueue* operationQueue);
    OperationQueue* operationQueue();

    void setItemUpdateFunction(std::function<void(bool, bool)> doUpdate) override;

    /**
     * @brief Sets the function that overlays the shown items at the given full paths as being deleted.
     */
    void setPendingDeleteFunction(std::function<void(std::vector<std::filesystem::path> const&)> markPendingDelete);
    const std::vector<NuiFileExplorer::Item>& items() const override;
    void onPathChange(std::filesystem::path const& path) override
    {
        navigateTo(path);
    }
    void navigateTo(std::filesystem::path const& path) override
    {
        listDirectory(path, WhenGone::ShowError);
    }
    void startIn(std::filesystem::path const& directory) override
    {
        listDirectory(directory, WhenGone::ShowParent);
    }
    void onRefresh() override
    {
        reapplySelectionOnce_ = true;
        navigateTo(currentPath_.value());
    }

    /**
     * @brief Lists the shown directory again. One that is gone, as after deleting or moving it on another side, is left
     *        for the nearest parent that is still there. A side that shows no directory stays as it is.
     */
    void onOutdated() override;

    /**
     * @brief What a side that replaces this one shows. The restored directory counts until this side listed any, which
     *        fails when the connection is lost again at once.
     */
    virtual SideModelSnapshot snapshot() const;

    /**
     * @brief Shows the listing of the side this one replaces, see openRestored().
     */
    virtual void showSnapshot(SideModelSnapshot const& snapshot);

    /**
     * @brief Lists the directory of the snapshot shown last, or the nearest parent that is still there. The old listing
     *        goes when that fails.
     */
    virtual void openRestored();

    Nui::Observed<std::filesystem::path> const& currentPath() const override
    {
        return currentPath_;
    }

    /**
     * @brief Lists the shown directory again when it is @p directory, for a file written into it.
     */
    void refreshIfShowing(std::filesystem::path const& directory)
    {
        const auto normalOf = [](std::filesystem::path const& path)
        {
            const auto normal = path.lexically_normal();
            return normal.has_filename() || !normal.has_relative_path() ? normal : normal.parent_path();
        };
        if (normalOf(listedPath_).generic_string() == normalOf(directory).generic_string())
            onRefresh();
    }
#ifdef NUI_SFTP_TEST_INJECTIONS
    /**
     * @brief Whether the side shows a listing, false until its first one arrived.
     */
    Nui::Observed<bool>& hasListing()
    {
        return hasListing_;
    }
#endif
    void goBack() override
    {
        if (preNavigatePath_.empty())
            return;
        listDirectory(preNavigatePath_, WhenGone::ShowParent);
    }

    /**
     *  @brief Current snapshot of the platform opener probe result. Defaults to all-capable;
     *         LocalSideModel overrides this once the backend probe completes. RemoteSideModel
     *         reads it through its localModel_ pointer so remote "Open" / "Open With" / watch
     *         variants can be grayed out in lockstep.
     */
    virtual SharedData::OpenerCapabilities openerCapabilities() const
    {
        return {};
    }

    /**
     * @brief Sets the function the "Synchronize..." entry of the context menu calls. The menu has no such entry
     *        without one.
     */
    void
    setOnSynchronize(std::function<void(std::filesystem::path localPath, std::filesystem::path remotePath)> callback);

    /**
     * @brief Sets the callback invoked whenever the favorites list changes. The callback
     *        receives the updated list as strings so the caller can persist it.
     *
     * @param callback Invoked on every add/remove.
     */
    void setOnFavoritesChanged(std::function<void(std::vector<std::string>)> callback);

    /**
     * @brief Sets the function called when this side created, renamed or deleted something without the operation
     *        queue, which leaves other sides outdated.
     */
    void setOnFilesChanged(std::function<void()> callback)
    {
        onFilesChanged_ = std::move(callback);
    }

    /**
     * @brief Marks a side of a session that lost its server: nothing goes there, the menu tells why.
     */
    void setDisconnected()
    {
        isDisconnected_ = true;
    }

    std::string transferRefusal() const override;
    void showTransferRefused() override;

    /**
     * @brief Takes the questions of this side off the screen as if the user cancelled them, for a side that is
     *        replaced.
     */
    void closeQuestions();

    NuiFileExplorer::IFavoritesProvider* favoritesProvider() override
    {
        return this;
    }
    std::shared_ptr<Nui::Observed<std::vector<std::filesystem::path>>> favorites() const override;
    /**
     * @brief Shares the favorites of @p first, for a second side of its kind. Before anything shows them.
     */
    void shareFavoritesOf(SideModel const& first)
    {
        favorites_ = first.favorites_;
    }
    void addFavorite(std::filesystem::path const& path) override;
    void removeFavorite(std::filesystem::path const& path) override;

  protected:
    /**
     * @brief What a listing does when its directory does not exist.
     */
    enum class WhenGone
    {
        ShowError,
        ShowParent
    };

    /**
     * @brief Navigates to @p path. Any other failure than a missing directory shows the error and stays.
     */
    virtual void listDirectory(std::filesystem::path const& path, WhenGone whenGone) = 0;

    /**
     * @brief Lists the parent of @p directory, which does not exist, when @p whenGone asks for that and the side did
     *        not move on. goBack() then leads to where the side was before, nowhere when that is gone as well.
     *
     * @return Whether it does, the missing directory is an error otherwise.
     */
    bool showParentOfGone(std::filesystem::path const& directory, WhenGone whenGone);

    /**
     * @brief Answers the questions about paths on the server, nullptr for a side that reaches none.
     */
    virtual FileEngine* serverFiles() const
    {
        return nullptr;
    }

    /**
     * @brief Replaces the favorites without telling the callback, for the list the side starts with.
     */
    void setFavorites(std::vector<std::string> const& favorites);

    /**
     * @brief The context menu entries that add the one selected directory to the favorites or remove it, none for
     *        another selection.
     */
    std::vector<NuiFileExplorer::ContextMenuItem>
    favoriteMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems);

    /**
     * @brief The context menu entries Rename and Delete with the separator after them, disabled where they do not
     *        apply to the selection.
     */
    std::vector<NuiFileExplorer::ContextMenuItem>
    renameAndDeleteMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems);

    /**
     * @brief A separator and the context menu entry to synchronize the selected directory with the one selected on the
     *        other side. Disabled with a hint unless the other side is shown, of the other kind and each side has
     *        exactly one selected. Disabled without a connection. Empty when neither
     *        setOnSynchronize nor setDisconnected was called.
     */
    std::vector<NuiFileExplorer::ContextMenuItem> synchronizeMenuItems(
        std::vector<NuiFileExplorer::Item> const& selectedItems,
        std::optional<NuiFileExplorer::OtherSide> const& otherSide
    );

    /**
     * @brief The band in the context menu that names the @p directory transferred items go to, for one the user does
     *        not see.
     *
     * @param textKey The text of the context menu around the directory, "{}" stands for it.
     */
    static NuiFileExplorer::ContextMenuItem transferTargetMenuItem(char const* textKey, std::string const& directory);

    /**
     * @brief @p text with @p directory in place of its "{}".
     */
    static Nui::ElementRenderer targetText(std::string const& text, std::string const& directory);

    /**
     * @brief The hint for a drop that goes to @p directory: @p icon and @p text, with the directory in place of its
     *        "{}".
     */
    static NuiFileExplorer::DropHint
    dropHintTo(Nui::ElementRenderer icon, std::string const& text, std::string const& directory);

    /**
     * @brief The hint for a drop that no side takes.
     */
    static NuiFileExplorer::DropHint refusedDropHint();

    /**
     * @brief Whether a transfer may go to its directory, tells the user when it may not. An empty one always may.
     */
    using TargetCheck = std::function<bool()>;

    /**
     * @brief @p mayTransfer, or a check that always lets the transfer go for an empty one.
     */
    static TargetCheck orAlways(TargetCheck mayTransfer)
    {
        if (mayTransfer)
            return mayTransfer;
        return []()
        {
            return true;
        };
    }

    /**
     * @brief A check for transfers into the directory @p target is at or still opens. They may go there unless the side
     *        fails to open it, also when the user moves on to another one.
     *
     * @param headerText Header of the message for a directory that could not be opened.
     */
    TargetCheck checkOfEnteredDirectory(SideModel const& target, std::string headerText);

    /**
     * @brief The item of @p items when it is a single directory with a path, nullptr otherwise. A directory whose name
     *        is not valid UTF-8 has none.
     */
    static NuiFileExplorer::Item const* onlyDirectoryOf(std::vector<NuiFileExplorer::Item> const& items);

    /**
     * @brief The UTF-8 path of @p item on its side, refused for the ".." entry and for names that are no single
     *        path segment.
     */
    virtual std::expected<std::string, Paths::PathError> itemPathText(NuiFileExplorer::Item const& item) const = 0;

    /**
     * @brief The full path of each of @p items for the list of a confirmation, the listed path for an item whose
     *        name is no single path segment.
     */
    std::vector<ConfirmDialog::OpenOptions::ListElement> pathList(std::vector<NuiFileExplorer::Item> const& items) const;

    /**
     * @brief Overlays the shown items at @p targets, UTF-8 paths as @ref itemPathText gives them, as being deleted
     *        until the next listing.
     */
    void markPendingDelete(std::vector<std::string> const& targets);

    /**
     * @brief Shows the directory @p item stands for: the parent for "..", else the item's own path, the side may
     *        already be loading another directory.
     */
    void navigateInto(NuiFileExplorer::Item const& item);

    /**
     * @brief See @ref setOnFilesChanged.
     */
    void announceFilesChanged()
    {
        if (onFilesChanged_)
            onFilesChanged_();
    }

    /**
     * @brief Tells the user the name in @p error cannot be used and why.
     */
    void showInvalidItemName(Paths::PathError const& error);

    /**
     * @brief Tells the user an action was refused because of the path in @p error.
     */
    void showPathRefused(std::string const& headerText, Paths::PathError const& error);

    /**
     * @brief Tells the user a transfer stopped because the destinations could not be checked, @p reason says why.
     */
    void showExistenceCheckFailed(std::string const& reason);

    /**
     * @brief Asks whether the existing item @p name may be replaced, runs @p onReplace when the user agrees.
     */
    void confirmReplaceOnRename(std::string const& name, std::function<void()> onReplace);

    /**
     * @brief Texts of the questions a transfer asks.
     */
    struct TransferPrompt
    {
        std::string headerText{};
        /** @brief Question for one item, formatted with the destination name and @ref destinationDirectory. */
        std::string singleText{};
        /** @brief Question for several items, formatted with their count and @ref destinationDirectory. */
        std::string multipleText{};
        std::string destinationDirectory{};
        std::string overwriteHeaderText{};
        std::string overwriteText{};
    };

    /**
     * @brief One transfer entry per item of @p items: the source @p sourceOf gives for it, the destination with the
     *        source's name in @p destinationDirectory. Refused when an item names no source or its name cannot be
     *        used at the destination.
     */
    template <typename EntryT, typename SourceOfT, typename DirectoryT>
    static std::expected<std::vector<EntryT>, Paths::PathError> transferCandidates(
        std::vector<NuiFileExplorer::Item> const& items,
        SourceOfT const& sourceOf,
        DirectoryT const& destinationDirectory
    )
    {
        std::vector<EntryT> candidates;
        candidates.reserve(items.size());
        for (auto const& item : items)
        {
            auto source = sourceOf(item);
            if (!source)
                return std::unexpected(source.error());
            const auto name = source->filename();
            if (!name)
                return std::unexpected(
                    Paths::PathError{.reason = Paths::PathRejection::Empty, .input = FileExplorer::pathText(*source)}
                );
            auto destination = FileExplorer::childOf(destinationDirectory, *name);
            if (!destination)
                return std::unexpected(destination.error());
            EntryT entry{};
            entry.source = *std::move(source);
            entry.destination = *std::move(destination);
            entry.isDirectory = item.isDirectory();
            if constexpr (requires { entry.isSymlink; })
                entry.isSymlink = item.isSymlink();
            if constexpr (requires { entry.sizeBytes; })
                entry.sizeBytes = item.size;
            if constexpr (requires { entry.mtime; })
            {
                entry.mtime = item.mtime;
                entry.mtimeNsec = item.mtimeNsec;
            }
            if constexpr (requires { entry.mtimePrecision; })
                entry.mtimePrecision = item.mtimePrecision;
            candidates.push_back(std::move(entry));
        }
        return candidates;
    }

    /**
     * @brief Asks whether to transfer @p candidates, checks which destinations exist, asks about each existing one
     *        and hands the accepted entries to @p onAccepted. Nothing is transferred when the check fails, or when the
     *        @p mayTransfer refuses before the first question or after any answer.
     */
    template <typename EntryT>
    void confirmTransfer(
        std::vector<EntryT> candidates,
        TransferPrompt prompt,
        TargetCheck mayTransfer,
        std::function<void(std::vector<EntryT>)> onAccepted
    )
    {
        mayTransfer = orAlways(std::move(mayTransfer));
        if (candidates.empty() || !mayTransfer())
            return;
        const auto text = candidates.size() > 1
            ? fmt::format(fmt::runtime(prompt.multipleText), candidates.size(), prompt.destinationDirectory)
            : fmt::format(
                  fmt::runtime(prompt.singleText),
                  candidates.front().destination.filename()->view(),
                  prompt.destinationDirectory
              );
        std::vector<ConfirmDialog::OpenOptions::ListElement> listItems;
        listItems.reserve(candidates.size());
        std::ranges::transform(
            candidates,
            std::back_inserter(listItems),
            [](EntryT const& candidate)
            {
                return ConfirmDialog::OpenOptions::ListElement{.text = FileExplorer::pathText(candidate.source)};
            }
        );

        confirmDialog_->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
            .headerText = prompt.headerText,
            .text = text,
            .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
            .focusButton = ConfirmDialog::Button::Yes,
            .listItems = std::move(listItems),
            .askedBy = this,
            .onClose = lifetime_.guarded(
                [this,
                    candidates = std::move(candidates),
                    prompt,
                    mayTransfer = std::move(mayTransfer),
                    onAccepted = std::move(onAccepted)](std::optional<ConfirmDialog::Button> button) mutable
                {
                    if (button != ConfirmDialog::Button::Yes)
                    {
                        Log::info("Transfer cancelled");
                        return;
                    }
                    if (!mayTransfer())
                        return;
                    checkDestinations<EntryT>(
                        std::move(candidates),
                        std::move(prompt),
                        mayTransfer,
                        [mayTransfer, onAccepted = std::move(onAccepted)](std::vector<EntryT> accepted)
                        {
                            if (!accepted.empty() && mayTransfer())
                                onAccepted(std::move(accepted));
                        }
                    );
                }
            ),
        });
    }

    /**
     * @brief The group of the language files with the texts of this kind of side.
     */
    char const* languageGroup() const
    {
        return origin() == SideOrigin::Local ? "localSideModel" : "remoteSideModel";
    }

    /**
     * @brief Asks for a new name of @p item and renames it at @p from, next to itself. Refuses an item that names no
     *        path.
     */
    template <typename PathT>
    void promptRename(NuiFileExplorer::Item const& item, std::expected<PathT, Paths::PathError> const& from)
    {
        if (!from)
            return showPathRefused(language->get(languageGroup(), "renameFailed"), from.error());

        inputDialog_->open({
            .whatFor = language->get(languageGroup(), "rename"),
            .prompt = fmt::format(fmt::runtime(language->get(languageGroup(), "renamePrompt")), item.name),
            .headerText = fmt::format(fmt::runtime(language->get(languageGroup(), "renameWithItem")), item.name),
            .initialValue = item.name,
            .isPassword = false,
            .askedBy = this,
            .onConfirm = lifetime_.guarded(
                [this, from = *from, currentName = item.name](std::optional<std::string> const& name)
                {
                    if (!name || name->empty() || *name == currentName)
                        return;
                    const auto directory = from.parent();
                    if (!directory)
                        return showPathRefused(
                            language->get(languageGroup(), "renameFailed"),
                            Paths::PathError{
                                .reason = Paths::PathRejection::EscapesRoot, .input = FileExplorer::pathText(from)
                            }
                        );
                    const auto to = FileExplorer::childOf(*directory, std::string_view{*name});
                    if (!to)
                        return showInvalidItemName(to.error());

                    Log::info("Renaming '{}' to '{}'.", FileExplorer::pathText(from), *name);
                    renameItem(from, *to, false);
                }
            ),
        });
    }

    /**
     * @brief Asks for the name of a new item of @p type and hands its path in the listed directory to @p create.
     *        Refuses a name the side cannot use for a single item.
     */
    template <typename PathT>
    void promptNewItem(NuiFileExplorer::Item::Type type, std::function<void(PathT const&)> create)
    {
        if (type != NuiFileExplorer::Item::Type::Directory && type != NuiFileExplorer::Item::Type::Regular)
            return Log::error("New items of type {} are not supported.", static_cast<int>(type));

        const bool isDirectory = type == NuiFileExplorer::Item::Type::Directory;
        inputDialog_->open({
            .whatFor = language->get(languageGroup(), isDirectory ? "newDirectory" : "newFile"),
            .prompt = language->get(languageGroup(), isDirectory ? "enterNewDirectoryName" : "enterNewFileName"),
            .headerText = language->get(languageGroup(), isDirectory ? "createNewDirectory" : "createNewFile"),
            .isPassword = false,
            .askedBy = this,
            .onConfirm = lifetime_.guarded(
                [this, create = std::move(create)](std::optional<std::string> const& name)
                {
                    if (!name)
                        return;
                    const auto directory = FileExplorer::parsePath<PathT>(listedPath_.generic_string());
                    if (!directory)
                        return showPathRefused(
                            language->get(languageGroup(), "createItemFailedTitle"), directory.error()
                        );
                    const auto path = FileExplorer::childOf(*directory, std::string_view{*name});
                    if (!path)
                        return showInvalidItemName(path.error());
                    Log::info("Creating new item: {}", FileExplorer::pathText(*path));
                    create(*path);
                }
            ),
        });
    }

    /**
     * @brief Renames @p from to @p to, asks before replacing an existing item and retries with @p overwrite.
     */
    template <typename PathT>
    void renameItem(PathT const& from, PathT const& to, bool overwrite)
    {
        auto onRenamed = lifetime_.guarded(
            [this, from, to, overwrite](bool success, std::string const& info)
            {
                if (success)
                {
                    Log::info("Renamed '{}' to '{}'.", FileExplorer::pathText(from), FileExplorer::pathText(to));
                    announceFilesChanged();
                    return onRefresh();
                }
                if (info == "backend.rename.targetExists" && !overwrite)
                {
                    return confirmReplaceOnRename(
                        std::string{to.filename()->view()},
                        lifetime_.guarded(
                            [this, from, to]()
                            {
                                renameItem(from, to, true);
                            }
                        )
                    );
                }
                const auto reason = language->translate(info);
                Log::error(
                    "Failed to rename '{}' to '{}': {}", FileExplorer::pathText(from), FileExplorer::pathText(to), reason
                );
                confirmDialog_->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get(languageGroup(), "renameFailed"),
                    .text = fmt::format(
                        fmt::runtime(language->get(languageGroup(), "failedToRenameItem")),
                        FileExplorer::pathText(from),
                        FileExplorer::pathText(to),
                        reason
                    ),
                    .buttons = ConfirmDialog::Button::Ok,
                });
            }
        );
        if constexpr (std::is_same_v<PathT, Paths::LocalPath>)
            FileEngine::renameLocal(from, to, overwrite, std::move(onRenamed));
        else if (auto* const server = serverFiles())
            server->rename(from, to, overwrite, std::move(onRenamed));
    }

    /**
     * @brief Checks which destinations of @p candidates exist, asks about each existing one with the overwrite texts
     *        of @p prompt and hands the accepted entries to @p onAccepted, also when none were accepted. Nothing is
     *        accepted and @p onAccepted is not called when the check fails, @p mayTransfer refuses after it or the user
     *        cancels a question.
     */
    template <typename EntryT>
    void checkDestinations(
        std::vector<EntryT> candidates,
        TransferPrompt prompt,
        TargetCheck mayTransfer,
        std::function<void(std::vector<EntryT>)> onAccepted
    )
    {
        using DestinationT = decltype(EntryT::destination);
        std::vector<DestinationT> destinations;
        destinations.reserve(candidates.size());
        std::ranges::transform(candidates, std::back_inserter(destinations), &EntryT::destination);

        auto onExists = lifetime_.guarded(
            [this,
                candidates = std::move(candidates),
                prompt = std::move(prompt),
                mayTransfer = std::move(mayTransfer),
                onAccepted = std::move(onAccepted)](std::vector<bool> exists, std::string const& info) mutable
            {
                if (mayTransfer && !mayTransfer())
                    return;
                // An unknown destination is never taken for absent, the transfer stops instead.
                if (exists.size() != candidates.size())
                    return showExistenceCheckFailed(
                        exists.empty() ? language->translate(info)
                                       : fmt::format("{} of {} answers", exists.size(), candidates.size())
                    );
                askOverwrites(
                    std::make_shared<FileExplorer::OverwriteDecisions<EntryT>>(std::move(candidates), std::move(exists)),
                    std::make_shared<TransferPrompt const>(std::move(prompt)),
                    std::move(onAccepted)
                );
            }
        );
        if constexpr (std::is_same_v<DestinationT, Paths::LocalPath>)
            FileEngine::existsBatchLocal(destinations, std::move(onExists));
        else if (auto* const server = serverFiles())
            server->existsBatchRemote(destinations, std::move(onExists));
    }

  private:
    template <typename EntryT>
    void askOverwrites(
        std::shared_ptr<FileExplorer::OverwriteDecisions<EntryT>> decisions,
        std::shared_ptr<TransferPrompt const> prompt,
        std::function<void(std::vector<EntryT>)> onAccepted
    )
    {
        const auto* question = decisions->nextQuestion();
        if (question == nullptr)
        {
            auto accepted = decisions->takeAccepted();
            if (!accepted)
                return Log::info("The overwrite question was cancelled, nothing is transferred.");
            return onAccepted(*std::move(accepted));
        }

        const auto destination = FileExplorer::pathText(question->destination);
        Log::info("The destination '{}' exists, asking whether to overwrite it.", destination);
        confirmDialog_->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
            .headerText = prompt->overwriteHeaderText,
            .text = prompt->overwriteText,
            .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No | ConfirmDialog::Button::All |
                ConfirmDialog::Button::None | ConfirmDialog::Button::Cancel,
            .focusButton = ConfirmDialog::Button::No,
            .listItems = {{.text = destination}},
            .askedBy = this,
            .onClose = lifetime_.guarded(
                [this, decisions, prompt, onAccepted](std::optional<ConfirmDialog::Button> button)
                {
                    decisions->answer(overwriteAnswerOf(button));
                    askOverwrites(decisions, prompt, onAccepted);
                }
            ),
        });
    }

    void notifyFavoritesChanged();

    /**
     * @brief The icon URL the grid shows for @p entry.
     */
    std::string iconOf(SharedData::DirectoryEntry const& entry) const;

    /**
     * @brief The answer a button of the overwrite question stands for. Closing the dialog without a button (Escape,
     *        another dialog replacing it) cancels.
     */
    static FileExplorer::OverwriteAnswer overwriteAnswerOf(std::optional<ConfirmDialog::Button> button);

  protected:

    /**
     * @brief The parent of the listed @p directory to offer as "..", nullopt for a root.
     */
    virtual std::optional<std::filesystem::path> parentOf(std::filesystem::path const& directory) const = 0;

    /**
     * @brief Makes @p directory the current one, its listing is still to come. goBack() leads to the one before.
     */
    void enter(std::filesystem::path directory);

    /**
     * @brief Tells the user that @p directory could not be listed, for @p reason unless that is empty.
     */
    void showListingFailed(std::filesystem::path const& directory, std::string const& reason);

    /**
     * @brief Shows the directory of the shown items again after a navigation failed, without listing it again.
     */
    void revertNavigation();

    /**
     * @brief Shows the listing of @p directory. A reply for a directory the side has navigated away from is dropped,
     *        so no item carries the path of another directory.
     */
    virtual void onDirectoryListing(
        std::filesystem::path const& directory,
        std::optional<std::vector<SharedData::DirectoryEntry>> directoryEntries,
        std::string const& reason = {}
    );

  protected:
    Persistence::UiOptions uiOptions_;
    ConfirmDialog* confirmDialog_;
    InputDialog* inputDialog_;
    FilePropertyDialog* filePropertyDialog_;
    ArchiveTransferDialog* archiveTransferDialog_;
    std::vector<NuiFileExplorer::Item> items_{};
    OperationQueue* operationQueue_{nullptr};
    Nui::Observed<std::filesystem::path> currentPath_{};
    /** @brief The directory the shown items were listed from, currentPath_ runs ahead while a listing loads. */
    std::filesystem::path listedPath_{};
    /** @brief The directory the side could not open last, until it goes there again. */
    std::optional<std::filesystem::path> unopenedPath_{};
    /** @brief The directory of the side this one replaces, until this side listed one. */
    std::optional<std::filesystem::path> restoredDirectory_{};
    TEST_ONLY(Nui::Observed<bool> hasListing_{false};)
    /** @brief Where goBack() leads. */
    std::filesystem::path preNavigatePath_{};
    /** @brief Where goBack() leads from the directory of the shown items, for when the next one cannot be opened. */
    std::filesystem::path previousOfListed_{};
    std::function<void(bool, bool)> refreshCallback_{nullptr};
    std::function<void(std::vector<std::filesystem::path> const&)> pendingDeleteCallback_{};
    bool reapplySelectionOnce_{false};
    std::shared_ptr<Nui::Observed<std::vector<std::filesystem::path>>> favorites_{
        std::make_shared<Nui::Observed<std::vector<std::filesystem::path>>>()
    };
    std::function<void(std::vector<std::string>)> onFavoritesChanged_{};
    std::function<void()> onFilesChanged_{};
    bool isDisconnected_{false};
    std::function<void(std::filesystem::path, std::filesystem::path)> onSynchronize_{};
    /** @brief Guards callbacks that can arrive after the side model is gone, like RPC replies and dialog closes. */
    Utility::LifetimeToken lifetime_{};
};