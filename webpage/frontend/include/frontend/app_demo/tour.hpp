#pragma once

#include <frontend/app_demo/tour_player.hpp>
#include <frontend/app_demo/world.hpp>

#include <optional>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief A step of the walkthrough.
     */
    struct TourStep
    {
        /** @brief Names the picture of the step, walkthrough-<name>-dark and walkthrough-<name>-light. */
        char const* name;
        char const* title;
        char const* text;
        /** @brief What the picture shows. */
        char const* pictureDescription;
        /** @brief Checks the step off. */
        Milestone milestone;
        /** @brief What a pointer does to show it. */
        std::vector<TourAction> actions{};
        /** @brief The panel the step needs, a session without it is not used. Unset for the step that opens one. */
        std::optional<Target> panel{};
    };

    std::vector<TourStep> tourSteps();

    /**
     * @brief Everything the pointer does for a step, from any state the window may be in: closes what is open over the
     *        session and opens a session when there is none to use.
     */
    std::vector<TourAction> completeActions(TourStep const& step);

    /** @brief The button that lists the saved layouts. */
    Target layoutSelect();
    /** @brief The layout of this page in that list. */
    Target layoutOption();
}
