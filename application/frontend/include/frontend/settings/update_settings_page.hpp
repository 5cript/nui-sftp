#pragma once

#include <nui/event_system/event_context.hpp>

/**
 * @brief Shows changed values of the settings page, then those of the rest of the page.
 *
 * Event handlers on the settings page do this on their own. Everything else that changes a setting calls it, such as
 * the callbacks of dialogs, replies of the backend and listeners.
 *
 * @param settingsContext The event context of the settings page.
 */
inline void updateSettingsPage(Nui::EventContext& settingsContext)
{
    settingsContext.sync();
    Nui::globalEventContext.sync();
}
