#pragma once

#include <frontend/opening/file_shelves.hpp>
#include <frontend/tube/scene_state.hpp>

#include <functional>
#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief Files that are on their way through the tube.
     */
    class TransferRuns
    {
      public:
        struct Callbacks
        {
            /**
             * @brief The newest transfer went on.
             */
            std::function<void(double share, double bytesPerSecond)> onProgress;
            /**
             * @brief A file is complete on its new side.
             */
            std::function<void(Shipment const&)> onArrive;
        };

        explicit TransferRuns(Callbacks callbacks);
        ~TransferRuns();
        TransferRuns(TransferRuns const&) = delete;
        TransferRuns& operator=(TransferRuns const&) = delete;
        TransferRuns(TransferRuns&&) = delete;
        TransferRuns& operator=(TransferRuns&&) = delete;

        bool hasRoom() const;
        bool isIdle() const;

        /**
         * @param isFlying False when no tube is drawn. The transfer is shorter then.
         */
        void add(Shipment shipment, bool isFlying);

        /**
         * @brief Moves everything on. The page is updated when something changed.
         */
        void advance(float elapsed);

        /**
         * @brief Writes the bytes that fly into a picture.
         *
         * @param areTilesShown Without the tiles there is no place where the bytes could come from.
         * @param placeOf Finds the place of a tile in the world of the picture.
         */
        void compose(
            Tube::SceneState& state,
            bool areTilesShown,
            std::function<Tube::Vector3(Nui::val const&)> const& placeOf
        ) const;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
