#pragma once

#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/file_explorer/copy_candidates.hpp>
#include <frontend/file_explorer/side_model.hpp>
#include <frontend/file_explorer/transfer_candidates.hpp>

#include <ui5-sap-icons/icons/move.hpp>

#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/**
 * @brief A side that moves and copies items within the machine it shows, see actionsOnSide(): the questions about
 *        drops, pastes and what already exists there.
 *
 * @tparam RequestT What is asked of the queue that moves and copies on that machine.
 */
template <typename RequestT>
class MovingSideModel : public SideModel
{
  public:
    using SideModel::SideModel;

    /**
     * @brief Asks whether to move or copy @p items into the listed directory, or its subdirectory @p subDir, the
     *        button of @p suggested first in focus. Items dropped where they already are need no question for a
     *        move, nothing happens. A side that cannot copy asks whether to move.
     */
    void onDropOnSide(
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir,
        NuiFileExplorer::DropAction suggested
    ) override
    {
        using NuiFileExplorer::DropAction;

        const auto actions = actionsOnSide();
        if (!actions.any())
            return SideModel::onDropOnSide(items, subDir, suggested);
        auto candidates = copyCandidates(items, subDir);
        if (!candidates)
            return showPathRefused(language->get("sideModel", "copyFailedTitle"), candidates.error());
        // Items let go where they already are were most likely dropped by accident, a move would not change anything.
        if (candidates->empty() || doesNothing(*candidates, suggested))
            return;

        const auto destination = candidates->front().destination.parent().value_or(Path{});
        const auto text = candidates->size() > 1
            ? fmt::format(
                  fmt::runtime(language->get(
                      "sideModel", actions.copy ? "dropMultipleConfirmText" : "dropMultipleMoveConfirmText"
                  )),
                  candidates->size(),
                  FileExplorer::pathText(destination)
              )
            : fmt::format(
                  fmt::runtime(
                      language->get("sideModel", actions.copy ? "dropSingleConfirmText" : "dropSingleMoveConfirmText")
                  ),
                  candidates->front().destination.filename()->view(),
                  FileExplorer::pathText(destination)
              );
        auto buttonLabels = localizedButtonLabels();
        buttonLabels.yes = language->get("sideModel", "moveButton");
        buttonLabels.no = language->get("sideModel", "copyButton");
        const auto buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::Cancel;
        const auto otherButton = actions.copy ? ConfirmDialog::Button::No : ConfirmDialog::Button::Cancel;

        confirmDialog_->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Primary,
            .headerText = language->get("sideModel", actions.copy ? "dropConfirmTitle" : "dropMoveConfirmTitle"),
            .text = text,
            .buttons = buttons | otherButton,
            .focusButton = suggested == DropAction::Copy ? otherButton : ConfirmDialog::Button::Yes,
            .buttonLabels = std::move(buttonLabels),
            .listItems = pathList(items),
            .askedBy = this,
            .onClose = lifetime_.guarded(
                [this, candidates = *std::move(candidates)](std::optional<ConfirmDialog::Button> button) mutable
                {
                    if (button == ConfirmDialog::Button::Yes)
                        return copyOrMove(std::move(candidates), DropAction::Move);
                    if (button == ConfirmDialog::Button::No)
                        return copyOrMove(std::move(candidates), DropAction::Copy);
                    Log::info("The drop was cancelled");
                }
            ),
        });
    }

    /**
     * @brief Moves or copies @p items into the listed directory, or its subdirectory @p subDir, asking only about
     *        destinations that exist. @p onQueued runs once the backend queued them.
     */
    void onPasteOnSide(
        std::vector<NuiFileExplorer::Item> const& items,
        std::optional<std::string> const& subDir,
        NuiFileExplorer::DropAction action,
        std::function<void()> onQueued
    ) override
    {
        auto candidates = copyCandidates(items, subDir);
        if (!candidates)
            return showPathRefused(language->get("sideModel", "copyFailedTitle"), candidates.error());
        copyOrMove(*std::move(candidates), action, std::move(onQueued));
    }

    /**
     * @brief Moves or copies @p items into the directory this side is at or still opens, asking only about
     *        destinations that exist. Nothing goes there when the side fails to open it.
     */
    void onSendToSide(std::vector<NuiFileExplorer::Item> const& items, NuiFileExplorer::DropAction action) override
    {
        const auto header = language->get("sideModel", "copyFailedTitle");
        auto candidates = FileExplorer::parsePath<Path>(currentPath_.value().generic_string()) >>= gimo::and_then(
            [this, &items](Path const& directory)
            {
                return candidatesInto(items, directory);
            }
        );
        if (!candidates)
            return showPathRefused(header, candidates.error());
        copyOrMove(*std::move(candidates), action, {}, checkOfEnteredDirectory(*this, header));
    }

  protected:
    using Entry = typename decltype(RequestT::entries)::value_type;
    using Path = decltype(Entry::source);

    /**
     * @brief Where @p item is on the machine of this side. A listed name that is no single path segment, like "..",
     *        names no item.
     */
    virtual std::expected<Path, Paths::PathError> pathOf(NuiFileExplorer::Item const& item) const = 0;

    /**
     * @brief Queues @p request. @p onAck runs once with why it was not queued, or with nothing.
     */
    virtual void enqueueCopy(RequestT request, std::function<void(std::optional<std::string> const& error)> onAck) = 0;

    /**
     * @brief The hint for a drop of @p dragged from a side of this kind, see onDropOnSide() and copyOrMove().
     */
    std::optional<NuiFileExplorer::DropHint> dropHintWithinSide(NuiFileExplorer::DraggedItems const& dragged) const
    {
        const auto actions = actionsOnSide();
        if (!actions.any())
            return actions.moveRefusal.empty() ? std::nullopt : std::optional{refusedDropHint()};
        if (!targetDirectory(dragged.subDir))
            return std::nullopt;
        const auto candidates = copyCandidates(dragged.items, dragged.subDir);
        if (!candidates || FileExplorer::findIntoItself(*candidates) != nullptr)
            return refusedDropHint();
        if (doesNothing(*candidates, dragged.suggested))
            return std::nullopt;
        return moveOrCopyHint(dragged.subDir);
    }

    /**
     * @brief The hint for a drop that is moved or copied into the listed directory, or its subdirectory @p subDir.
     */
    std::optional<NuiFileExplorer::DropHint> moveOrCopyHint(std::optional<std::string> const& subDir) const
    {
        const auto directory = targetDirectory(subDir);
        if (!directory)
            return std::nullopt;
        return dropHintTo(
            Ui5Icons::move(),
            language->get("fileExplorer", actionsOnSide().copy ? "moveOrCopyTarget" : "moveTarget"),
            FileExplorer::pathText(*directory)
        );
    }

    /**
     * @brief The listed directory, or its subdirectory @p subDir.
     */
    std::expected<Path, Paths::PathError> targetDirectory(std::optional<std::string> const& subDir) const
    {
        return FileExplorer::parsePath<Path>(listedPath_.generic_string()) >>=
            gimo::and_then(
                [&subDir](Path const& listed)
                {
                    return FileExplorer::targetDirectoryOf(listed, subDir);
                }
            );
    }

    /**
     * @brief Shows why copying or moving did not start.
     */
    void showCopyFailed(std::string const& reason)
    {
        confirmDialog_->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
            .headerText = language->get("sideModel", "copyFailedTitle"),
            .text = reason,
            .buttons = ConfirmDialog::Button::Ok,
        });
    }

  private:
    /**
     * @brief The entries that copy or move @p items into the listed directory, or its subdirectory @p subDir.
     */
    std::expected<std::vector<Entry>, Paths::PathError>
    copyCandidates(std::vector<NuiFileExplorer::Item> const& items, std::optional<std::string> const& subDir) const
    {
        return targetDirectory(subDir) >>=
            gimo::and_then(
                [this, &items](Path const& directory)
                {
                    return candidatesInto(items, directory);
                }
            );
    }

    /**
     * @brief The entries that copy or move @p items into @p directory.
     */
    std::expected<std::vector<Entry>, Paths::PathError>
    candidatesInto(std::vector<NuiFileExplorer::Item> const& items, Path const& directory) const
    {
        return FileExplorer::transferCandidates<Entry>(
            items,
            [this](NuiFileExplorer::Item const& item)
            {
                return pathOf(item);
            },
            directory
        );
    }

    /**
     * @brief Whether a drop of @p candidates has no effect: they are where they would go, and are not to be copied.
     */
    bool doesNothing(std::vector<Entry> const& candidates, NuiFileExplorer::DropAction suggested) const
    {
        const auto copies = suggested == NuiFileExplorer::DropAction::Copy && actionsOnSide().copy;
        return !copies && FileExplorer::areInPlace(candidates);
    }

    /**
     * @brief Copies or moves @p candidates after asking about each existing destination. A move of an item to where it
     *        is does nothing, a copy of it is put next to it under a free name. @p onQueued runs once the backend
     *        queued them. Nothing is queued when @p mayTransfer refuses once the destinations are checked.
     */
    void copyOrMove(
        std::vector<Entry> candidates,
        NuiFileExplorer::DropAction action,
        std::function<void()> onQueued = {},
        TargetCheck mayTransfer = {}
    )
    {
        using NuiFileExplorer::DropAction;

        if (auto const* const intoItself = FileExplorer::findIntoItself(candidates))
            return showCopyFailed(
                fmt::format(
                    fmt::runtime(language->get("sideModel", "copyIntoItself")),
                    FileExplorer::pathText(intoItself->source)
                )
            );

        auto [elsewhere, inPlace] = FileExplorer::splitCandidates(std::move(candidates));
        const auto move = action == DropAction::Move;
        // Nothing can be replaced by a copy that gets a free name.
        auto duplicates = move ? std::vector<Entry>{} : std::move(inPlace);
        auto enqueue = lifetime_.guarded(
            [this, duplicates = std::move(duplicates), move, onQueued = std::move(onQueued)](
                std::vector<Entry> accepted
            )
            {
                accepted.insert(accepted.end(), duplicates.begin(), duplicates.end());
                if (accepted.empty())
                    return;
                enqueueCopy(
                    {.entries = std::move(accepted), .move = move},
                    lifetime_.guarded(
                        [this, onQueued](std::optional<std::string> const& error)
                        {
                            if (!error)
                            {
                                if (onQueued)
                                    onQueued();
                                return;
                            }
                            const auto reason = language->translate(*error);
                            Log::error("Failed to queue the copy or move: {}", reason);
                            showCopyFailed(reason);
                        }
                    )
                );
            }
        );
        if (elsewhere.empty())
            return enqueue({});
        checkDestinations<Entry>(
            std::move(elsewhere),
            {
                .overwriteHeaderText = language->get("sideModel", "copyOverwriteHeader"),
                .overwriteText = language->get("sideModel", "copyOverwriteText"),
            },
            std::move(mayTransfer),
            std::move(enqueue)
        );
    }
};
