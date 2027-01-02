#pragma once

#include <nui-file-explorer/item.hpp>
#include <nui-file-explorer/side_id.hpp>
#include <nui-file-explorer/side_kind_settings.hpp>

#include <nui/event_system/observed_value.hpp>

#include <cstdint>
#include <vector>

namespace NuiFileExplorer
{
    class Side;

    /**
     * @brief The items copied or cut last on any side of a file explorer.
     */
    struct Clipboard
    {
        SideId source{};
        std::vector<Item> items{};
        /**
         * @brief The items move when they are pasted on a side of the kind they come from.
         */
        bool cut{false};
        /**
         * @brief Grows with every copy or cut, tells a finished paste whether the clipboard is still the one it took.
         */
        std::uint64_t sequence{0};
    };

    /**
     * @brief What a side asks the file explorer it is part of. The side next to it changes while it lives.
     */
    class ISideHost
    {
      public:
        virtual ~ISideHost() = default;
        ISideHost() = default;
        ISideHost(ISideHost const&) = delete;
        ISideHost(ISideHost&&) = delete;
        ISideHost& operator=(ISideHost const&) = delete;
        ISideHost& operator=(ISideHost&&) = delete;

        /**
         * @brief The side shown in the other column, nullptr when there is only one or @p side is hidden.
         */
        virtual Side* shownNextTo(Side const& side) = 0;

        /**
         * @brief The side items of @p side go to, see SideColumns::partnerOf.
         */
        virtual Side* partnerOf(Side const& side) = 0;

        /**
         * @brief The first side of the kind @p kind, also a hidden one, nullptr when there is none.
         */
        virtual Side* firstOf(SideKind const& kind) = 0;

        /**
         * @brief The side with the id @p id, also a hidden one, nullptr when it is none of this file explorer.
         */
        virtual Side* findSide(SideId const& id) = 0;

        virtual Clipboard& clipboard() = 0;

        /**
         * @brief The kinds a column can show, in the order of the origin menu. Only the labels and reasons change.
         */
        virtual Nui::Observed<std::vector<SideKindSettings>> const& kinds() const = 0;

        /**
         * @brief Whether the user can switch between one and two columns.
         */
        virtual bool offersColumnChoice() const = 0;

        /**
         * @brief Hides the other column, or shows it again when @p side is the only one shown.
         */
        virtual void toggleOtherColumn(Side& side) = 0;

        /**
         * @brief Shows a side of the kind @p kind in the column of @p side.
         */
        virtual void showInColumnOf(Side& side, SideKind const& kind) = 0;

        virtual void swapColumns() = 0;
    };
}
