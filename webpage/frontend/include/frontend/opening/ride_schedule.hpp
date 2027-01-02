#pragma once

#include <cstddef>

namespace NuiSftpPage::Opening
{
    /**
     * @brief Divides the scrolling through the opening between the camera and the excerpts of the app.
     *
     * The dive into the tube and the way out of it are as long as the window makes them. In between every excerpt has
     * the same number of pixels, whatever the size of the window, so each one can be read.
     */
    class RideSchedule
    {
      public:
        /**
         * @param excerptCount How many excerpts pass by, one after the other.
         */
        explicit RideSchedule(std::size_t excerptCount);

        /**
         * @param way The pixels of scrolling from the first screen to the end of the ride.
         */
        void setWay(float way);

        /**
         * @param share How much of the way is scrolled, 0 to 1.
         * @return The progress of the camera, see Tube::Ride.
         */
        float cameraAt(float share) const;

        /**
         * @brief How many excerpts have passed: 1.5 in the middle of the second one.
         *
         * Negative before the first one, and above their number after the last one.
         */
        float passedAt(float share) const;

        /**
         * @brief A number of pixels as a share of the way.
         */
        float shareOf(float pixels) const;

      private:
        float excerptCount_;
        float way_ = 1.0f;
        float start_ = 0.0f;
        float length_ = 1.0f;
    };
}
