#include <frontend/file_explorer/side_model.hpp>
#include <frontend/test_injections.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>
#include <script-nui-components/popup_menu.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/attributes/class.hpp>
#include <nui/frontend/elements/div.hpp>
#include <nui/frontend/elements/span.hpp>

#include <ui5-sap-icons/icons/add-favorite.hpp>
#include <ui5-sap-icons/icons/decline.hpp>
#include <ui5-sap-icons/icons/delete.hpp>
#include <ui5-sap-icons/icons/edit.hpp>
#include <ui5-sap-icons/icons/synchronize.hpp>
#include <ui5-sap-icons/icons/unfavorite.hpp>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <unordered_set>

namespace
{
    Nui::ElementRenderer dropHintLabel(Nui::ElementRenderer icon, Nui::ElementRenderer text)
    {
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return Nui::Elements::fragment(
            std::move(icon),
            div{
                TEST_ID("drop-hint")
                class_ = "file-explorer-target",
            }(
                std::move(text)
            )
        );
        // clang-format on
    }
}

void SideModel::operationQueue(OperationQueue* operationQueue)
{
    operationQueue_ = operationQueue;
}
OperationQueue* SideModel::operationQueue()
{
    return operationQueue_;
}

void SideModel::setOnFavoritesChanged(std::function<void(std::vector<std::string>)> callback)
{
    onFavoritesChanged_ = std::move(callback);
}

std::shared_ptr<Nui::Observed<std::vector<std::filesystem::path>>> SideModel::favorites() const
{
    return favorites_;
}

void SideModel::setFavorites(std::vector<std::string> const& favorites)
{
    std::vector<std::filesystem::path> paths;
    paths.reserve(favorites.size());
    std::ranges::transform(
        favorites,
        std::back_inserter(paths),
        [](std::string const& favorite)
        {
            return std::filesystem::path{favorite};
        }
    );
    *favorites_ = std::move(paths);
}

void SideModel::addFavorite(std::filesystem::path const& path)
{
    if (std::ranges::contains(favorites_->value(), path))
        return;
    favorites_->push_back(path);
    notifyFavoritesChanged();
}

void SideModel::removeFavorite(std::filesystem::path const& path)
{
    if (std::erase(favorites_->value(), path) == 0)
        return;
    favorites_->modifyNow();
    notifyFavoritesChanged();
}

void SideModel::notifyFavoritesChanged()
{
    if (!onFavoritesChanged_)
        return;
    std::vector<std::string> favorites;
    favorites.reserve(favorites_->value().size());
    std::ranges::transform(
        favorites_->value(),
        std::back_inserter(favorites),
        [](std::filesystem::path const& favorite)
        {
            return favorite.generic_string();
        }
    );
    onFavoritesChanged_(std::move(favorites));
}

std::vector<NuiFileExplorer::ContextMenuItem>
SideModel::favoriteMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems)
{
    if (selectedItems.size() != 1 || !selectedItems.front().isDirectoryLike())
        return {};
    const auto pathText = itemPathText(selectedItems.front());
    if (!pathText)
        return {};

    const auto path = std::filesystem::path{*pathText};
    const bool isFavorite = std::ranges::contains(favorites_->value(), path);
    return {
        ScriptNuiComponents::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", isFavorite ? "removeFromFavorites" : "addToFavorites"),
            isFavorite ? Ui5Icons::unfavorite() : Ui5Icons::add_favorite(),
            lifetime_.guarded(
                [this, path, isFavorite]()
                {
                    if (isFavorite)
                        removeFavorite(path);
                    else
                        addFavorite(path);
                }
            )
        ),
        ScriptNuiComponents::PopupMenu::separator(),
    };
}

NuiFileExplorer::Item const* SideModel::onlyDirectoryOf(std::vector<NuiFileExplorer::Item> const& items)
{
    if (items.size() != 1)
        return nullptr;
    auto const& item = items.front();
    return item.isDirectoryLike() && !item.isParentLink && item.nameIsValidUtf8 ? &item : nullptr;
}

void SideModel::setOnSynchronize(std::function<void(std::filesystem::path, std::filesystem::path)> callback)
{
    onSynchronize_ = std::move(callback);
}

Nui::ElementRenderer SideModel::targetText(std::string const& text, std::string const& directory)
{
    using namespace Nui::Attributes;
    using Nui::Elements::span;

    constexpr std::string_view placeholder{"{}"};
    const auto place = std::min(text.find(placeholder), text.size());
    const auto after = std::min(place + placeholder.size(), text.size());
    const auto words = [](std::string value) -> Nui::ElementRenderer
    {
        if (value.empty())
            return Nui::nil();
        return span{class_ = "file-explorer-target-words"}(std::move(value));
    };
    // clang-format off
    return Nui::Elements::fragment(
        words(text.substr(0, place)),
        span{class_ = "file-explorer-target-path"}(
            Nui::range(FileExplorer::pathPieces(directory)),
            [](auto, std::string const& piece) -> Nui::ElementRenderer
            {
                return span{}(piece);
            }
        ),
        words(text.substr(after))
    );
    // clang-format on
}

NuiFileExplorer::ContextMenuItem SideModel::transferTargetMenuItem(char const* textKey, std::string const& directory)
{
    return ScriptNuiComponents::PopupMenu::custom(
        [text = language->get("fileExplorer", "contextMenu", textKey), directory]() -> Nui::ElementRenderer
        {
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{
                TEST_ID("transfer-target")
                class_ = "file-explorer-target file-explorer-menu-target",
            }(
                targetText(text, directory)
            );
            // clang-format on
        }
    );
}

NuiFileExplorer::DropHint
SideModel::dropHintTo(Nui::ElementRenderer icon, std::string const& text, std::string const& directory)
{
    return {.label = dropHintLabel(std::move(icon), targetText(text, directory))};
}

NuiFileExplorer::DropHint SideModel::refusedDropHint()
{
    return {
        .label = dropHintLabel(
            Ui5Icons::decline(), Nui::Elements::span{}(language->get("fileExplorer", "dropNotSupported"))
        ),
        .refused = true,
    };
}

SideModel::TargetCheck SideModel::checkOfEnteredDirectory(SideModel const& target, std::string headerText)
{
    return [this, &target, directory = target.currentPath_.value(), headerText = std::move(headerText)]()
    {
        if (target.unopenedPath_ != directory)
            return true;
        const auto path = directory.generic_string();
        Log::error("{}: '{}' could not be opened", headerText, path);
        confirmDialog_->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
            .headerText = headerText,
            .text = fmt::format(fmt::runtime(language->get("sideModel", "failedToListDirectoryText")), path),
            .buttons = ConfirmDialog::Button::Ok,
        });
        return false;
    };
}

std::string SideModel::transferRefusal() const
{
    return isDisconnected_ ? language->get("fileExplorer", "origin", "notWhileConnectionLost") : std::string{};
}

void SideModel::showTransferRefused()
{
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("sessionFrontend", "connectionLost"),
        .text = transferRefusal(),
        .buttons = ConfirmDialog::Button::Ok,
    });
}

SideModelSnapshot SideModel::snapshot() const
{
    return {
        .directory = restoredDirectory_.value_or(currentPath_.value()),
        .listedDirectory = listedPath_,
        .items = items_,
        .previousDirectory = preNavigatePath_,
        .favorites = favorites_->value(),
        .places = std::nullopt,
    };
}

void SideModel::showSnapshot(SideModelSnapshot const& snapshot)
{
    *favorites_ = snapshot.favorites;
    items_ = snapshot.items;
    listedPath_ = snapshot.listedDirectory;
    currentPath_ = snapshot.listedDirectory;
    preNavigatePath_ = snapshot.previousDirectory;
    if (!snapshot.directory.empty())
        restoredDirectory_ = snapshot.directory;
}

void SideModel::openRestored()
{
    if (!restoredDirectory_)
        return;
    reapplySelectionOnce_ = true;
    const auto previous = preNavigatePath_;
    listDirectory(*restoredDirectory_, WhenGone::ShowParent);
    preNavigatePath_ = previous;
}

void SideModel::onOutdated()
{
    if (currentPath_.value().empty())
        return;
    reapplySelectionOnce_ = true;
    // A directory the user is just opening is not left, its error is for them to see.
    const auto whenGone = currentPath_.value() == listedPath_ ? WhenGone::ShowParent : WhenGone::ShowError;
    listDirectory(currentPath_.value(), whenGone);
}

bool SideModel::showParentOfGone(std::filesystem::path const& directory, WhenGone whenGone)
{
    if (whenGone != WhenGone::ShowParent || directory != currentPath_.value())
        return false;
    const auto parent = parentOf(directory);
    if (!parent)
        return false;
    unopenedPath_ = directory;
    auto previous = preNavigatePath_;
    listDirectory(*parent, whenGone);
    preNavigatePath_ = FileExplorer::isAtOrBelow(previous, directory) ? std::filesystem::path{} : std::move(previous);
    return true;
}

std::vector<NuiFileExplorer::ContextMenuItem> SideModel::synchronizeMenuItems(
    std::vector<NuiFileExplorer::Item> const& selectedItems,
    std::optional<NuiFileExplorer::OtherSide> const& otherSide
)
{
    namespace Snc = ScriptNuiComponents;

    if (!onSynchronize_ && !isDisconnected_)
        return {};

    const auto label = language->get("fileExplorer", "contextMenu", "synchronize");
    auto const* const own = onlyDirectoryOf(selectedItems);
    const auto isOtherKind = otherSide && otherSide->kind != kind();
    auto const* const other = isOtherKind ? onlyDirectoryOf(otherSide->selectedItems) : nullptr;
    const auto hint = [&]()
    {
        const auto text = [](char const* key)
        {
            return language->get("fileExplorer", "contextMenu", key);
        };
        if (isDisconnected_)
            return transferRefusal();
        if (!otherSide || !otherSide->isShown)
            return text("synchronizeOneSideHint");
        return text(isOtherKind ? "synchronizeHint" : "synchronizeSameKindHint");
    };
    if (!own || !other || isDisconnected_)
        return {
            Snc::PopupMenu::separator(),
            Snc::PopupMenu::item(
                label,
                Ui5Icons::synchronize(),
                {},
                /*disabled=*/true,
                /*shortcut=*/{},
                hint()
            ),
        };

    const auto isLocal = origin() == SideOrigin::Local;
    return {
        Snc::PopupMenu::separator(),
        Snc::PopupMenu::item(
            label,
            Ui5Icons::synchronize(),
            lifetime_.guarded(
                [this, localPath = (isLocal ? own : other)->fullPath, remotePath = (isLocal ? other : own)->fullPath]()
                {
                    onSynchronize_(localPath, remotePath);
                }
            )
        ),
    };
}

std::vector<NuiFileExplorer::ContextMenuItem>
SideModel::renameAndDeleteMenuItems(std::vector<NuiFileExplorer::Item> const& selectedItems)
{
    using Nui::Attributes::class_;
    using Nui::Elements::span;

    return {
        ScriptNuiComponents::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "rename"),
            Ui5Icons::edit(),
            [this, selectedItems]()
            {
                onRename(selectedItems.front());
            },
            selectedItems.size() != 1
        ),
        ScriptNuiComponents::PopupMenu::item(
            language->get("fileExplorer", "contextMenu", "delete"),
            span{class_ = "file-explorer-menu-delete-icon"}(Ui5Icons::delete_()),
            [this, selectedItems]()
            {
                onDelete(selectedItems);
            },
            selectedItems.empty()
        ),
        ScriptNuiComponents::PopupMenu::separator(),
    };
}

std::vector<ConfirmDialog::OpenOptions::ListElement>
SideModel::pathList(std::vector<NuiFileExplorer::Item> const& items) const
{
    std::vector<ConfirmDialog::OpenOptions::ListElement> list;
    list.reserve(items.size());
    std::ranges::transform(
        items,
        std::back_inserter(list),
        [this](NuiFileExplorer::Item const& item)
        {
            return ConfirmDialog::OpenOptions::ListElement{
                .text = itemPathText(item).value_or(item.fullPath.generic_string()),
            };
        }
    );
    return list;
}

void SideModel::navigateInto(NuiFileExplorer::Item const& item)
{
    if (item.isParentLink)
        return navigateTo(item.fullPath);
    const auto path = itemPathText(item);
    if (!path)
        return showPathRefused(language->get("sideModel", "failedToListDirectory"), path.error());
    navigateTo(std::filesystem::path{*path});
}

void SideModel::showInvalidItemName(Paths::PathError const& error)
{
    Log::error("Refusing the name {}", error.toString());
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("fileExplorer", "invalidItemNameHeader"),
        .text = fmt::format(
            fmt::runtime(language->get("fileExplorer", "invalidItemName")),
            error.input,
            language->get("fileExplorer", "nameRejection", FileExplorer::nameRejectionKey(error.reason))
        ),
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void SideModel::showPathRefused(std::string const& headerText, Paths::PathError const& error)
{
    Log::error("{}: {}", headerText, error.toString());
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = headerText,
        .text = error.toString(),
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void SideModel::showExistenceCheckFailed(std::string const& reason)
{
    Log::error("Transfer stopped, the existence check failed: {}", reason);
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("fileExplorer", "existenceCheckFailedHeader"),
        .text = fmt::format(fmt::runtime(language->get("fileExplorer", "existenceCheckFailed")), reason),
        .buttons = ConfirmDialog::Button::Ok,
    });
}

void SideModel::confirmReplaceOnRename(std::string const& name, std::function<void()> onReplace)
{
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("fileExplorer", "renameTargetExistsHeader"),
        .text = fmt::format(fmt::runtime(language->get("fileExplorer", "renameTargetExists")), name),
        .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
        .focusButton = ConfirmDialog::Button::No,
        .askedBy = this,
        .onClose =
            [onReplace = std::move(onReplace)](std::optional<ConfirmDialog::Button> button)
        {
            if (button == ConfirmDialog::Button::Yes)
                onReplace();
        },
    });
}

void SideModel::closeQuestions()
{
    confirmDialog_->closeQuestionOf(this);
    inputDialog_->closeQuestionOf(this);
    archiveTransferDialog_->closeQuestionOf(this);
}

FileExplorer::OverwriteAnswer SideModel::overwriteAnswerOf(std::optional<ConfirmDialog::Button> button)
{
    if (button == ConfirmDialog::Button::Yes)
        return FileExplorer::OverwriteAnswer::Yes;
    if (button == ConfirmDialog::Button::No)
        return FileExplorer::OverwriteAnswer::No;
    if (button == ConfirmDialog::Button::All)
        return FileExplorer::OverwriteAnswer::All;
    if (button == ConfirmDialog::Button::None)
        return FileExplorer::OverwriteAnswer::None;
    return FileExplorer::OverwriteAnswer::Cancel;
}

void SideModel::setItemUpdateFunction(std::function<void(bool, bool)> doUpdate)
{
    refreshCallback_ = std::move(doUpdate);
}

void SideModel::setPendingDeleteFunction(
    std::function<void(std::vector<std::filesystem::path> const&)> markPendingDelete
)
{
    pendingDeleteCallback_ = std::move(markPendingDelete);
}

void SideModel::markPendingDelete(std::vector<std::string> const& targets)
{
    if (!pendingDeleteCallback_ || targets.empty())
        return;

    const std::unordered_set<std::string_view> targetSet{targets.begin(), targets.end()};
    std::vector<std::filesystem::path> fullPaths;
    for (auto const& item : items_)
    {
        const auto path = itemPathText(item);
        if (path && targetSet.contains(*path))
            fullPaths.push_back(item.fullPath);
    }
    pendingDeleteCallback_(fullPaths);
    Nui::globalEventContext.executeActiveEventsImmediately();
}
const std::vector<NuiFileExplorer::Item>& SideModel::items() const
{
    return items_;
}

std::string SideModel::iconOf(SharedData::DirectoryEntry const& entry) const
{
    if (entry.isDirectoryLike())
        return "nui://app.example/icons/folder.svg";
    if (entry.type == SharedData::DirectoryEntry::FileType::BlockDevice)
        return "nui://app.example/icons/hard-drive.svg";

    const auto extension = std::filesystem::path{entry.name}.extension().generic_string();
    if (const auto icon = uiOptions_.fileGridExtensionIcons.find(extension);
        icon != uiOptions_.fileGridExtensionIcons.end())
        return fmt::format("nui://app.example/{}", icon->second);
    return "nui://app.example/icons/file.svg";
}

void SideModel::enter(std::filesystem::path directory)
{
    if (unopenedPath_ == directory)
        unopenedPath_.reset();
    if (currentPath_.value() == listedPath_)
        previousOfListed_ = preNavigatePath_;
    // Listing a directory again is no step to go back from.
    if (currentPath_.value() != directory)
        preNavigatePath_ = currentPath_.value();
    currentPath_ = std::move(directory);
}

void SideModel::revertNavigation()
{
    // What the side before this one showed is not kept in place of a directory that is gone.
    if (restoredDirectory_)
    {
        items_.clear();
        listedPath_.clear();
    }
    if (currentPath_.value() != listedPath_)
    {
        unopenedPath_ = currentPath_.value();
        preNavigatePath_ = previousOfListed_;
        currentPath_ = listedPath_;
        currentPath_.modifyNow();
    }
    // Showing the listed items again, sorted and with their selection, also ends the side's loading state.
    if (refreshCallback_)
        refreshCallback_(true, true);
}

void SideModel::showListingFailed(std::filesystem::path const& directory, std::string const& reason)
{
    const auto path = directory.generic_string();
    auto text = reason.empty()
        ? fmt::format(fmt::runtime(language->get("sideModel", "failedToListDirectoryText")), path)
        : fmt::format(fmt::runtime(language->get("sideModel", "failedToListDirectoryReasonText")), path, reason);
    confirmDialog_->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("sideModel", "failedToListDirectory"),
        .text = std::move(text),
        .buttons = ConfirmDialog::Button::Ok,
        .askedBy = this,
    });
}

void SideModel::onDirectoryListing(
    std::filesystem::path const& directory,
    std::optional<std::vector<SharedData::DirectoryEntry>> directoryEntries,
    std::string const& reason
)
{
    if (directory != currentPath_.value())
    {
        Log::debug("Dropping the listing of '{}', the side moved on.", directory.generic_string());
        return;
    }

    if (!directoryEntries)
    {
        Log::error("Failed to list directory: {}", reason);
        showListingFailed(directory, reason);
        return revertNavigation();
    }

    // Servers send "." and "..", the parent link below stands for the parent instead.
    std::erase_if(
        *directoryEntries,
        [](auto const& entry)
        {
            return entry.name == "." || entry.name == "..";
        }
    );
    listedPath_ = directory;
    restoredDirectory_.reset();

    std::vector<NuiFileExplorer::Item> items{};
    items.reserve(directoryEntries->size() + 1);
    if (auto parent = parentOf(directory); parent)
        items.push_back(NuiFileExplorer::Item::parentLink(*std::move(parent), "nui://app.example/icons/folder.svg"));
    std::ranges::transform(
        *directoryEntries,
        std::back_inserter(items),
        [this, &directory](SharedData::DirectoryEntry& entry)
        {
            auto fullPath = directory / entry.name;
            auto icon = iconOf(entry);
            auto item = NuiFileExplorer::Item{std::move(entry), std::move(icon)};
            item.fullPath = std::move(fullPath);
            return item;
        }
    );

    items_ = std::move(items);
    if (refreshCallback_)
    {
        refreshCallback_(true, reapplySelectionOnce_);
        reapplySelectionOnce_ = false;
    }
#ifdef NUI_SFTP_TEST_INJECTIONS
    if (!hasListing_.value())
    {
        hasListing_ = true;
        Nui::globalEventContext.executeActiveEventsImmediately();
    }
#endif
}