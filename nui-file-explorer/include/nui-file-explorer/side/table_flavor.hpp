#pragma once

#include <nui-file-explorer/side/flavor_implementation.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/abort_controller.hpp>
#include <nui/frontend/api/mouse_event.hpp>
#include <nui/frontend/dom/basic_element.hpp>
#include <nui/frontend/val.hpp>

#include <vector>
#include <optional>
#include <memory>

namespace NuiFileExplorer
{
    class TableFlavor : public FlavorImplementation
    {
      public:
        TableFlavor(Side& impl, Side* otherSide);
        ~TableFlavor();
        Nui::ElementRenderer operator()() override;

      private:
        /**
         * @brief Watches the size of the table element rendered last, and of no other.
         */
        void observeTableSize();

        void initPixelWidths();

        /**
         * @brief Takes the current column widths as those the user chose for the current width of the table.
         */
        void rememberChosenWidths();

        /**
         * @brief Scales the chosen column widths to the new width of the table.
         */
        void onTableWidthChanged(double tableWidth);

        static constexpr int columnCount = 4;
        static constexpr int resizeDragThreshold = 4;
        static constexpr int minimumColumnWidth = 40;

        /**
         * @brief Column widths and the width of the table they were chosen for. Every scaling starts from these, so
         * neither rounding nor the minimum width adds up over many size changes.
         */
        struct ChosenWidths
        {
            std::vector<std::optional<int>> columns{};
            double tableWidth{0.0};
        };

        Nui::Observed<std::vector<std::optional<int>>> columnPixelWidths_;
        ChosenWidths chosenWidths_{};
        double tableWidth_{0.0};
        /** @brief Expires with this flavor, a late callback of the observer does nothing then. */
        std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
        Nui::val resizeObserver_;
        Nui::WebApi::AbortController mouseMoveAbort_;
        std::weak_ptr<Nui::Dom::BasicElement> tableRef_;
        Nui::val window_;
    };
}
