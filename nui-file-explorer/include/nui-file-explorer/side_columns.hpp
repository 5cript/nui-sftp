#pragma once

#include <nui-file-explorer/side_id.hpp>
#include <nui-file-explorer/side_identity.hpp>
#include <nui-file-explorer/side_kind.hpp>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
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
     * @brief Which sides the columns show, to show the same in another file explorer. The sides are named by their
     *        index in @ref sides.
     */
    struct ColumnLayout
    {
        /**
         * @brief The kinds of all sides, hidden ones included, in the order they were made.
         */
        std::vector<SideKind> sides{};
        std::size_t left{0};
        /**
         * @brief Nothing when the file explorer never had a second column.
         */
        std::optional<std::size_t> right{};
        /**
         * @brief The only column shown, nothing while both are.
         */
        std::optional<Column> only{};
    };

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

        /**
         * @brief The side items of @p side go to: the one next to it. While @p side is the only one shown, a hidden
         *        side of another kind, the one in the hidden column first. nullptr when there is none or @p side is
         *        hidden itself.
         */
        SideT* partnerOf(SideT const& side) const
        {
            const auto column = columnOf(side);
            if (!column)
                return nullptr;
            const auto kind = side.identity().kind;
            auto* const other = *column == Column::Left ? right_ : left_;
            if (hasTwoColumns() || (other && other->identity().kind != kind))
                return other;
            return findIf(
                [&kind](SideT const& candidate)
                {
                    return candidate.identity().kind != kind;
                }
            );
        }

        /**
         * @brief Whether the kind of the first side is in the right column, a hidden one included. Nothing while both
         *        columns have the same kind or no second side was made yet.
         */
        std::optional<bool> isFirstKindOnRight() const
        {
            if (!left_ || !right_ || left_->identity().kind == right_->identity().kind)
                return std::nullopt;
            return right_->identity().kind == sides_.front()->identity().kind;
        }

        /**
         * @brief Swaps the columns unless the kind of the first side already is where @p onRight says. Does nothing
         *        while both columns have the same kind.
         *
         * @return Whether the columns were swapped.
         */
        bool showFirstKindOnRight(bool onRight)
        {
            if (isFirstKindOnRight().value_or(onRight) == onRight)
                return false;
            swap();
            return true;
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
         * @brief Shows a side of the kind @p kind in @p column, the first one that the other column does not show. A
         *        single column takes the side in the hidden column first, and hides the side it showed before there.
         *        Does nothing when the column is not shown or shows that kind already.
         */
        void show(SideKind const& kind, Column column)
        {
            auto* const before = shownIn(column);
            if (!before || before->identity().kind == kind)
                return;
            if (hasTwoColumns())
            {
                put(kind, column);
                return;
            }
            auto*& hidden = sideIn(otherColumnOf(column));
            if (hidden && hidden->identity().kind == kind)
                std::swap(left_, right_);
            else if (put(kind, column))
                hidden = before;
        }

        /**
         * @brief Makes sure a column shows a side of the kind @p kind. A single column gets a second one with it, of
         *        two columns the right one changes.
         *
         * @return The side, nullptr when there is none of that kind and none can be made.
         */
        SideT* reveal(SideKind const& kind)
        {
            for (const auto column : {Column::Left, Column::Right})
            {
                if (auto* const side = shownIn(column); side && side->identity().kind == kind)
                    return side;
            }
            const auto column = only_ ? otherColumnOf(*only_) : Column::Right;
            if (!put(kind, column))
                return nullptr;
            only_.reset();
            return shownIn(column);
        }

        void swap()
        {
            std::swap(left_, right_);
            if (only_)
                only_ = otherColumnOf(*only_);
        }

        ColumnLayout layout() const
        {
            ColumnLayout result{.left = indexOf(*left_), .only = only_};
            std::ranges::transform(
                sides_,
                std::back_inserter(result.sides),
                [](std::shared_ptr<SideT> const& side)
                {
                    return side->identity().kind;
                }
            );
            if (right_)
                result.right = indexOf(*right_);
            return result;
        }

        /**
         * @brief Shows what @p layout says and makes the sides that are missing for it.
         *
         * @return False without a change of the columns when @p layout does not fit the kinds of the sides here, or a
         *         missing side cannot be made.
         */
        bool restore(ColumnLayout const& layout)
        {
            if (!fits(layout))
                return false;
            for (auto const& kind : layout.sides | std::views::drop(sides_.size()))
            {
                if (!make(kind))
                    return false;
            }
            left_ = sides_[layout.left].get();
            right_ = layout.right ? sides_[*layout.right].get() : nullptr;
            only_ = layout.only;
            return true;
        }

      private:
        std::size_t indexOf(SideT const& side) const
        {
            const auto found = std::ranges::find(sides_, &side, &std::shared_ptr<SideT>::get);
            return static_cast<std::size_t>(std::ranges::distance(sides_.begin(), found));
        }

        /**
         * @brief Whether @p layout starts with the sides there are and shows two different ones, or a single column
         *        that has a side.
         */
        bool fits(ColumnLayout const& layout) const
        {
            const auto isSameKind = [](std::shared_ptr<SideT> const& side, SideKind const& kind)
            {
                return side->identity().kind == kind;
            };
            if (layout.sides.size() < sides_.size() ||
                !std::ranges::equal(sides_, layout.sides | std::views::take(sides_.size()), isSameKind))
                return false;
            if (layout.left >= layout.sides.size())
                return false;
            if (!layout.right)
                return layout.only == Column::Left;
            return *layout.right < layout.sides.size() && *layout.right != layout.left;
        }

        SideT*& sideIn(Column column)
        {
            return column == Column::Left ? left_ : right_;
        }

        /**
         * @brief Puts a side of the kind @p kind into @p column, unless it has one. Never the side of the other
         *        column.
         *
         * @return Whether the column has a side of that kind now.
         */
        bool put(SideKind const& kind, Column column)
        {
            auto*& current = sideIn(column);
            if (current && current->identity().kind == kind)
                return true;
            auto const* const other = sideIn(otherColumnOf(column));
            auto* side = findIf(
                [&](SideT const& candidate)
                {
                    return candidate.identity().kind == kind && &candidate != other;
                }
            );
            if (!side)
                side = make(kind);
            if (!side)
                return false;
            current = side;
            return true;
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
