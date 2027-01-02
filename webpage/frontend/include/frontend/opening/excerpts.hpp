#pragma once

#include <frontend/tube/ride.hpp>
#include <frontend/tube/scene_state.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <cstddef>
#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The part of the picture that is free for an excerpt, in pixels.
     */
    struct ExcerptRoom
    {
        float left = 0.0f;
        float top = 0.0f;
        float width = 1.0f;
        float height = 1.0f;
    };

    /**
     * @brief Parts of the app that come through the tube, one after the other. The table of them is in the source file.
     *
     * Each one comes near, stays in front of the viewer for most of its part of the ride, and leaves past the viewer.
     * It answers to clicks and keys while it stays.
     */
    class Excerpts
    {
      public:
        Excerpts();
        ~Excerpts();
        Excerpts(Excerpts const&) = delete;
        Excerpts& operator=(Excerpts const&) = delete;
        Excerpts(Excerpts&&) = delete;
        Excerpts& operator=(Excerpts&&) = delete;

        /**
         * @brief All of them, for the ride.
         */
        Nui::ElementRenderer operator()();

        /**
         * @brief One of them as ordinary content that does not move by itself.
         */
        Nui::ElementRenderer still(std::size_t index);

        static std::size_t count();

        /**
         * @brief Lays out every excerpt for this room. Only for the ride.
         */
        void setRoom(ExcerptRoom const& room);

        struct Moment
        {
            /**
             * @brief How many excerpts have passed, see RideSchedule.
             */
            float passed;
            /**
             * @brief 0 to 1, takes all of them back.
             */
            float opacity;
        };

        /**
         * @brief Puts every excerpt where it is right now.
         *
         * @param shift How far the picture of the tube is moved down on the page.
         */
        void place(
            Moment const& moment,
            Tube::Ride const& ride,
            Tube::SceneState const& state,
            Tube::ViewSize const& view,
            float shift
        );

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
