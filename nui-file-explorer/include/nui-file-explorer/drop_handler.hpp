#pragma once

#include <nui-file-explorer/side_identity.hpp>

#include <optional>

namespace NuiFileExplorer
{
    /**
     * @brief Who carries out a drop or paste.
     */
    enum class DropHandler
    {
        /**
         * @brief Nobody, the items come from another file explorer.
         */
        Nobody,
        /**
         * @brief The side that takes the items moves or copies them.
         */
        TargetSide,
        /**
         * @brief The side the items come from uploads or downloads them.
         */
        SourceSide,
        /**
         * @brief Items from the desktop are uploaded into the side that takes them.
         */
        UploadToTarget,
    };

    /**
     * @brief Decides who carries out a drop or paste.
     *
     * @param source The side the items come from, nothing for items from the desktop.
     * @param target The side that takes the items.
     * @param other The side next to @p target, if there is one.
     */
    inline DropHandler dropHandlerOf(
        std::optional<Ids::SideId> const& source,
        SideIdentity const& target,
        std::optional<SideIdentity> const& other
    )
    {
        if (!source)
            return target.origin == SideOrigin::Local ? DropHandler::TargetSide : DropHandler::UploadToTarget;
        if (*source == target.id)
            return DropHandler::TargetSide;
        if (!other || *source != other->id)
            return DropHandler::Nobody;
        return other->origin == target.origin ? DropHandler::TargetSide : DropHandler::SourceSide;
    }
}
