#pragma once

#include <nui-file-explorer/side_id.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_kind.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace NuiFileExplorer
{
    enum class Column
    {
        Left,
        Right
    };

    inline Column otherColumnOf(Column column)
    {
        return column == Column::Left ? Column::Right : Column::Left;
    }

    /**
     * @brief The sides of a file explorer and which of them its one or two columns show. A side is kept once it was
     *        made, a column that stops showing it only hides it. There are at most two sides of a kind, the second one
     *        is made when it is first needed.
     *
     * @tparam SideT Has the member function identity(), which returns a SideIdentity.
     */
    template <typename SideT>
    class SideColumns
    {
      public:
        /**
         * @param first Shown in the left column.
         * @param second Of another kind, shown in the right column. Without it there is only the left column.
         * @param makeSide Makes the second side of a kind.
         */
        SideColumns(
            std::shared_ptr<SideT> first,
            std::shared_ptr<SideT> second,
            std::function<std::shared_ptr<SideT>(SideKind const&)> makeSide
        )
            : sides_{std::move(first)}
            , makeSide_{std::move(makeSide)}
            , left_{sides_.front().get()}
            , right_{second.get()}
        {
            if (second)
                sides_.push_back(std::move(second));
            else
                only_ = Column::Left;
        }

        /**
         * @brief All sides, hidden ones included, in the order they were made.
         */
        std::vector<std::shared_ptr<SideT>> const& all() const
        {
            return sides_;
        }

        /**
         * @brief The side with the id @p id, also a hidden one, nullptr when there is none.
         */
        SideT* find(SideId const& id) const
        {
            return findIf(
                [&id](SideT const& side)
                {
                    return side.identity().id == id;
                }
            );
        }

        /**
         * @brief The first side of the kind @p kind, also a hidden one, nullptr when there is none.
         */
        SideT* firstOf(SideKind const& kind) const
        {
            return findIf(
                [&kind](SideT const& side)
                {
                    return side.identity().kind == kind;
                }
            );
        }

        /**
         * @brief The side @p column shows, nullptr when only the other column is there.
         */
        SideT* shownIn(Column column) const
        {
            if (only_ && *only_ != column)
                return nullptr;
            return column == Column::Left ? left_ : right_;
        }

        /**
         * @brief The column that shows @p side, nothing for a hidden side.
         */
        std::optional<Column> columnOf(SideT const& side) const
        {
            for (const auto column : {Column::Left, Column::Right})
            {
                if (shownIn(column) == &side)
                    return column;
            }
            return std::nullopt;
        }

        /**
         * @brief The side shown next to @p side, nullptr when there is none or @p side is hidden itself.
         */
        SideT* shownNextTo(SideT const& side) const
        {
            const auto column = columnOf(side);
            return column ? shownIn(otherColumnOf(*column)) : nullptr;
        }

        bool hasTwoColumns() const
        {
            return !only_;
        }

        /**
         * @brief Hides the other column. Does nothing when @p column is not shown.
         */
        void showOnly(Column column)
        {
            if (shownIn(column))
                only_ = column;
        }

        /**
         * @brief Shows the column hidden by @ref showOnly again. A file explorer that never had a second column gets a
         *        second side of the kind it shows.
         */
        void showBoth()
        {
            if (!only_)
                return;
            auto*& hidden = sideIn(otherColumnOf(*only_));
            if (!hidden)
                hidden = make(sideIn(*only_)->identity().kind);
            if (hidden)
                only_.reset();
        }

        /**
         * @brief Shows a side of the kind @p kind in @p column, the first one that the other column does not show.
         *        Does nothing when the column is not shown or shows that kind already.
         */
        void show(SideKind const& kind, Column column)
        {
            auto*& shown = sideIn(column);
            auto*& other = sideIn(otherColumnOf(column));
            if (!shownIn(column) || shown->identity().kind == kind)
                return;
            auto* const side = findIf(
                [&](SideT const& candidate)
                {
                    return candidate.identity().kind == kind && (only_ || &candidate != other);
                }
            );
            // The side kept in the hidden column trades places, a side is never in both.
            if (side && side == other)
                other = shown;
            if (auto* const next = side ? side : make(kind))
                shown = next;
        }

        void swap()
        {
            std::swap(left_, right_);
            if (only_)
                only_ = otherColumnOf(*only_);
        }

      private:
        SideT*& sideIn(Column column)
        {
            return column == Column::Left ? left_ : right_;
        }

        template <typename PredicateT>
        SideT* findIf(PredicateT const& predicate) const
        {
            const auto found = std::ranges::find_if(
                sides_,
                [&predicate](std::shared_ptr<SideT> const& side)
                {
                    return predicate(*side);
                }
            );
            return found == sides_.end() ? nullptr : found->get();
        }

        SideT* make(SideKind const& kind)
        {
            auto side = makeSide_ ? makeSide_(kind) : nullptr;
            if (!side)
                return nullptr;
            return sides_.emplace_back(std::move(side)).get();
        }

        std::vector<std::shared_ptr<SideT>> sides_;
        std::function<std::shared_ptr<SideT>(SideKind const&)> makeSide_;
        SideT* left_;
        SideT* right_;
        /**
         * @brief The only column shown, nothing while both are.
         */
        std::optional<Column> only_{};
    };
}
