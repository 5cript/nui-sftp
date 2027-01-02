#pragma once

#include <nui-file-explorer/item.hpp>

#include <utility/format_bytes.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/dom/basic_element.hpp>

#include <memory>
#include <string>
#include <utility>

namespace NuiFileExplorer
{
    class SelectionManager;

    class ItemWithInternals
    {
      public:
        enum class SearchHighlight
        {
            Off,
            Highlight,
            Muted
        };

        friend SelectionManager;

        bool isSelected() const
        {
            return selected_->value();
        }

        void isSelected(bool value)
        {
            if (selected_->value() != value)
                *selected_ = value;
        }

        explicit ItemWithInternals(Item const& sourceItem)
            : item{sourceItem}
            , element{}
            , displayFilename{sourceItem.displayName()}
            , displaySize{Utility::formatBytes(static_cast<long long>(sourceItem.size))}
            , displayPerms{sourceItem.lsStyleTypePermsUserGroup()}
            , displayMtime{sourceItem.readableMTime()}
            , searchHighlighted_{std::make_shared<Nui::Observed<SearchHighlight>>(SearchHighlight::Off)}
            , isDropHovered_{std::make_shared<Nui::Observed<bool>>(false)}
            , isPendingDelete_{std::make_shared<Nui::Observed<bool>>(false)}
            , selected_{std::make_shared<Nui::Observed<bool>>(false)}
            , index_{std::make_shared<Nui::Observed<std::size_t>>(0u)}
        {}

        /**
         * @brief Takes the place of a freshly listed @p other, if the element of this one shows the same.
         *
         * Marks of the previous listing are removed, the selection stays.
         */
        bool takeOver(ItemWithInternals const& other)
        {
            const auto looksTheSame = item.fullPath == other.item.fullPath && item.type == other.item.type &&
                item.isDirectoryLike() == other.item.isDirectoryLike() &&
                item.isParentLink == other.item.isParentLink && item.icon == other.item.icon &&
                displayFilename == other.displayFilename && displaySize == other.displaySize &&
                displayPerms == other.displayPerms && displayMtime == other.displayMtime;
            if (!looksTheSame)
                return false;

            item = other.item;
            searchHighlight(SearchHighlight::Off);
            isDropHovered(false);
            isPendingDelete(false);
            return true;
        }

        /**
         * @brief Sets the place of the item in the listing, its element has it as data-index.
         */
        void index(std::size_t value)
        {
            index_->assignChecked(value);
        }

        auto observeIndex() const
        {
            return Nui::observe(index_).generate(
                [](std::size_t value)
                {
                    return std::to_string(value);
                }
            );
        }

        bool isSelectable() const
        {
            return !item.isParentLink;
        }

        auto observeClassRelevant(auto&& fn) const
        {
            return Nui::observe(selected_, searchHighlighted_, isDropHovered_, isPendingDelete_)
                .generate(std::forward<decltype(fn)>(fn));
        }

        auto observeSelected(auto&& fn) const
        {
            return Nui::observe(selected_).generate(std::forward<decltype(fn)>(fn));
        }

        SearchHighlight searchHighlight() const
        {
            return searchHighlighted_->value();
        }

        void searchHighlight(SearchHighlight value)
        {
            searchHighlighted_->assignChecked(value);
        }

        bool isDropHovered() const
        {
            return isDropHovered_->value();
        }

        void isDropHovered(bool value)
        {
            isDropHovered_->assignChecked(value);
        }

        bool isPendingDelete() const
        {
            return isPendingDelete_->value();
        }

        void isPendingDelete(bool value)
        {
            if (isPendingDelete_->value() != value)
                *isPendingDelete_ = value;
        }

      public:
        Item item;
        std::weak_ptr<Nui::Dom::BasicElement> element;

        // Display strings precomputed at construction so per-render passes don't have to
        // re-format N items every time the reactive graph fires.
        std::string displayFilename;
        std::string displaySize;
        std::string displayPerms;
        std::string displayMtime;

      private:
        std::shared_ptr<Nui::Observed<SearchHighlight>> searchHighlighted_;
        std::shared_ptr<Nui::Observed<bool>> isDropHovered_;
        /** @brief A delete of the item is queued, the mark lasts until the next listing. */
        std::shared_ptr<Nui::Observed<bool>> isPendingDelete_;
        std::shared_ptr<Nui::Observed<bool>> selected_;
        std::shared_ptr<Nui::Observed<std::size_t>> index_;
    };

    /**
     * @brief A row of a listing. Elements refer to it, so it keeps its address when rows are added, erased or moved.
     */
    using ItemRow = std::shared_ptr<ItemWithInternals>;
}