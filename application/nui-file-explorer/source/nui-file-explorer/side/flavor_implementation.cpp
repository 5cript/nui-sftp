#include "nui/frontend/api/console.hpp"
#include <nui-file-explorer/side/flavor_implementation.hpp>
#include <nui-file-explorer/side.hpp>
#include <nui-file-explorer/preprocessor.hpp>
#include <nui-file-explorer/drop_event_extractor.hpp>
#include <nui-file-explorer/drop_handler.hpp>
#include <nui-file-explorer/side_drag_type.hpp>
#include <nui-file-explorer/transfer_target.hpp>

#include <nui/frontend/api/json.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>

namespace NuiFileExplorer
{
    namespace
    {
        /**
         * @brief The drop effect for items this side moves or copies within itself, @p suggested when it can do that.
         */
        std::string dropEffectOf(SideActions const& actions, DropAction suggested)
        {
            if (!actions.any())
                return "none";
            const auto copies = actions.copy && (suggested == DropAction::Copy || !actions.move);
            return copies ? "copy" : "move";
        }

        bool isAmong(std::vector<Item> const& items, Item const& item)
        {
            return std::ranges::any_of(
                items,
                [&item](Item const& other)
                {
                    return other.fullPath == item.fullPath;
                }
            );
        }
    }

    FlavorImplementation::FlavorImplementation(Side& side)
        : side_{&side}
    {}
    SideImplementation& FlavorImplementation::impl() const
    {
        return *side_->impl_;
    }
    std::string FlavorImplementation::iconKindOf(Item const& item)
    {
        if (item.type == Item::Type::Directory)
            return "directory";
        if (item.isDirectoryLike())
            return "directory-link";
        return "file";
    }
    void FlavorImplementation::onDrop(Nui::WebApi::DragEvent event, std::optional<Item> const& droppedOnItem)
    {
        event.stopPropagation();
        event.preventDefault();

        auto eventExtracted = extractDropEvent(event, side_->identity().id, side_->model(), droppedOnItem);
        if (!eventExtracted.has_value())
            return;

        if (eventExtracted->delegatedToBackend)
            return;

        if (eventExtracted->externDroppedItems.has_value())
        {
            side_->model().onDropExternal(
                *eventExtracted->externDroppedItems,
                eventExtracted->internalDropSubdir,
                suggestedDropAction(event, true),
                eventExtracted->mayBeIncomplete
            );
            return;
        }

        if (!eventExtracted->sourceSide)
            return;

        auto* const source = impl().host->findSide(*eventExtracted->sourceSide);
        if (!source)
        {
            Nui::WebApi::Console::log("Items of another file explorer were dropped, they are ignored.");
            return;
        }

        const auto draggedItems = source->selectedItems();
        if (dropHandlerOf(source->identity().kind, side_->identity().kind) == DropHandler::SourceSide)
        {
            source->model().onTransfer(side_->model(), draggedItems, eventExtracted->internalDropSubdir);
            return;
        }

        // Dropping the dragged items on one of themselves is taken for a drag that was given up.
        if (droppedOnItem && isAmong(draggedItems, *droppedOnItem))
            return;
        side_->model().onDropOnSide(
            draggedItems, eventExtracted->internalDropSubdir, suggestedDropAction(event, false)
        );
    }

    int FlavorImplementation::resolveItemIndex(Nui::val target)
    {
        if (target.isNull() || target.isUndefined())
            return -1;
        auto node = target.call<Nui::val>("closest", "[data-index]"s);
        if (node.isNull() || node.isUndefined())
            return -1;
        auto idxAttr = node.call<Nui::val>("getAttribute", "data-index"s);
        if (idxAttr.isNull() || idxAttr.isUndefined())
            return -1;
        try
        {
            return std::stoi(idxAttr.as<std::string>());
        }
        catch (...)
        {
            return -1;
        }
    }

    void FlavorImplementation::setHoverItem(int index)
    {
        auto& items = impl().items.value();
        int next = index;
        if (next >= 0 &&
            (static_cast<std::size_t>(next) >= items.size() || !items[next]->item.isDirectoryLike()))
        {
            next = -1;
        }
        auto& current = impl().dropHoverIndex;
        if (next == current)
            return;
        if (current >= 0 && static_cast<std::size_t>(current) < items.size())
            items[current]->isDropHovered(false);
        if (next >= 0)
            items[next]->isDropHovered(true);
        current = next;
    }

    void FlavorImplementation::showDropHint(SideImplementation::DragPoint const& point)
    {
        if (impl().dragPoint == point)
            return;
        impl().dragPoint = point;
        impl().dropHint = dropHintAt(point);
    }

    std::optional<DropHint> FlavorImplementation::dropHintAt(SideImplementation::DragPoint const& point)
    {
        using Origin = DraggedItems::Origin;

        if (!point.bringsItems)
            return side_->model().dropHint({.origin = Origin::NoItem});

        auto const& items = impl().items.value();
        auto const* const item = point.itemIndex >= 0 && static_cast<std::size_t>(point.itemIndex) < items.size()
            ? &items[point.itemIndex]->item
            : nullptr;
        DraggedItems dragged{.origin = Origin::Desktop, .suggested = point.suggested};
        if (item)
        {
            auto target = transferTargetOf(*item);
            if (!target)
                return std::nullopt;
            dragged.subDir = *std::move(target);
        }
        if (point.source)
        {
            auto* const source = impl().host->findSide(*point.source);
            if (!source)
                return std::nullopt;
            const auto handler = dropHandlerOf(source->identity().kind, side_->identity().kind);
            dragged.origin = handler == DropHandler::TargetSide ? Origin::SameKind : Origin::OtherKind;
            dragged.items = source->selectedItems();
            const auto isOnItself = item && handler == DropHandler::TargetSide && isAmong(dragged.items, *item);
            if (dragged.items.empty() || isOnItself)
                return std::nullopt;
        }
        return side_->model().dropHint(dragged);
    }

    void FlavorImplementation::onDelegatedDragStart(Nui::WebApi::DragEvent event)
    {
        event.stopPropagation();

        // Preserve prior UX: only items that are part of the current selection can initiate a drag.
        const int index = resolveItemIndex(event.val()["target"]);
        auto& items = impl().items.value();
        if (index < 0 || static_cast<std::size_t>(index) >= items.size() || !items[index]->isSelected())
        {
            event.preventDefault();
            return;
        }

        auto dataTransferOpt = event.dataTransfer();
        if (!dataTransferOpt.has_value())
            return;

        Nui::val info = Nui::val::object();
        info.set("sideId", side_->identity().id.value());
        dataTransferOpt->setData("application/json", Nui::JSON::stringify(info));
        dataTransferOpt->setData(sideDragTypeOf(side_->identity().id), "1");
        event.val()["dataTransfer"].set("effectAllowed", "copyMove"s);
    }

    void FlavorImplementation::onDelegatedDragOver(Nui::WebApi::DragEvent event)
    {
        event.val().call<void>("preventDefault");
        const int index = resolveItemIndex(event.val()["target"]);

        // The cursor tells what a drop does: a side moves or copies items of its own kind, if it can, anything else is
        // transferred or taken from the desktop as a copy. The desktop never sees a move, it must not remove what it
        // dragged.
        const auto dataTransfer = event.dataTransfer();
        if (!dataTransfer)
            return;
        const auto types = dataTransfer->types();
        const auto sourceId = sideOfDragTypes(types);
        const auto foreign = foreignDragOf(types, STRINGIZE_EXPANDED(BROWSER_ENGINE) != "webkitgtk"s);
        if (sourceId || foreign != ForeignDrag::Unknown)
        {
            showDropHint({
                .source = sourceId,
                .itemIndex = index,
                .suggested = suggestedDropAction(event, !sourceId),
                .bringsItems = sourceId || foreign == ForeignDrag::Files,
            });
        }
        auto const& hint = impl().dropHint.value();
        const auto isRefused = hint && hint->refused;
        setHoverItem(isRefused ? -1 : index);
        const auto effect = [&]() -> std::string
        {
            if (isRefused)
                return "none";
            if (!sourceId)
                return "copy";
            auto* const source = impl().host->findSide(*sourceId);
            if (!source)
                return "none";
            if (dropHandlerOf(source->identity().kind, side_->identity().kind) == DropHandler::TargetSide)
                return dropEffectOf(side_->model().actionsOnSide(), suggestedDropAction(event, false));
            return "copy";
        }();
        event.val()["dataTransfer"].set("dropEffect", effect);
    }

    void FlavorImplementation::onDelegatedDragLeave(Nui::WebApi::DragEvent event)
    {
        auto related = event.val()["relatedTarget"];
        auto current = event.val()["currentTarget"];
        if (!related.isNull() && !related.isUndefined() && !current.isNull() && !current.isUndefined() &&
            current.call<bool>("contains", related))
        {
            return;
        }
        setHoverItem(-1);
        impl().endDrag();
    }

    void FlavorImplementation::onDelegatedDrop(Nui::WebApi::DragEvent event)
    {
        const int index = resolveItemIndex(event.val()["target"]);
        setHoverItem(-1);
        impl().endDrag();

        auto& items = impl().items.value();
        std::optional<Item> droppedOn;
        if (index >= 0 && static_cast<std::size_t>(index) < items.size())
            droppedOn = items[index]->item;
        onDrop(std::move(event), droppedOn);
    }
}