#pragma once

#include <nui-file-explorer/side/flavor_implementation.hpp>

#include <nui/frontend/api/abort_controller.hpp>
#include <nui/frontend/api/mouse_event.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/api/resize_observer.hpp>
#include <nui/frontend/api/drag_event.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <nui/utility/move_detector.hpp>

#include <chrono>

namespace NuiFileExplorer
{
    class Side;

    /**
     * @brief The items in a grid of tiles, for the icon and the tiles view.
     */
    class IconFlavor : public FlavorImplementation
    {
      public:
        static constexpr std::chrono::milliseconds boxDragMinimumTimeToDifferentiateClick{150};

        /**
         * @brief How a tile shows its item.
         */
        enum class Layout
        {
            /**
             * @brief The name below the icon.
             */
            Icons,
            /**
             * @brief Name, size and modification time beside the icon.
             */
            Tiles
        };

        IconFlavor(Side& impl, Side* otherSide, Layout layout);
        ~IconFlavor();
        IconFlavor(const IconFlavor&) = delete;
        IconFlavor& operator=(const IconFlavor&) = delete;
        IconFlavor(IconFlavor&&) = default;
        IconFlavor& operator=(IconFlavor&&) = default;

        Nui::ElementRenderer operator()() override;

      private:
        void onBoxDragMouseMove(Nui::WebApi::MouseEvent event);
        void onBoxDragMouseUp(Nui::WebApi::MouseEvent event);
        void onBoxDragStart(Nui::WebApi::MouseEvent event);

        /**
         * @brief The name below the icon, or name, size and modification time beside it.
         */
        Nui::ElementRenderer itemLabel(ItemWithInternals const& item) const;

      private:
        Nui::MoveDetector moveDetector_{};
        Layout layout_;

        std::weak_ptr<Nui::Dom::BasicElement> gridRef_{};
        std::weak_ptr<Nui::Dom::BasicElement> selectBox_{};

        // Used for select rectangle:
        double startX_{0.};
        double startY_{0.};

        Nui::WebApi::AbortController mouseMoveAbort_{};
        Nui::WebApi::AbortController mouseUpAbort_{};

        std::chrono::steady_clock::time_point mouseDownTime_{};

        // Used to prevent click events after drag box.
        bool shallClick_{true};
        bool boxDragActive_{false};

        std::unique_ptr<Nui::WebApi::ResizeObserver> gridLayoutObserver_{};
    };
}