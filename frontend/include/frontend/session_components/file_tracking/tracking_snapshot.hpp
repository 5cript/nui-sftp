#pragma once

#include <frontend/session_components/file_tracking/panel_state.hpp>
#include <frontend/session_components/file_tracking/tracking_model.hpp>

#include <array>
#include <string>

namespace FileTracking
{
    /**
     * @brief What the File Tracking panel shows, for the panel of the session that replaces this one.
     */
    struct TrackingSnapshot
    {
        TrackingModel model{};
        Selection selection{};
        DetailTab detailTab{DetailTab::Conflicts};
        std::string filter{};
        /** @brief Which groups are not folded, in the order of outlinerGroupOrder. */
        std::array<bool, outlinerGroupOrder.size()> expanded{true, true, true, true, true, true};
    };
}
