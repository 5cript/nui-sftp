#pragma once

#include <nui/frontend/element_renderer.hpp>
#include <script-nui-components/dialog.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

/**
 * @brief The keys that close a dialog. One that comes up while the user types in a terminal or an editor wants Enter,
 *        Space or Escape held until the border around the button is closed, so nobody closes it unread. The press never
 *        reaches what gets the focus back.
 */
class DialogKeys
{
  public:
    using Button = ScriptNuiComponents::Dialog::Button;

    /**
     * @param dialogId The id of the dialog's element.
     * @param close Closes the dialog with the button, or without one after Escape.
     */
    DialogKeys(std::string dialogId, std::function<void(std::optional<Button>)> close);
    ~DialogKeys();
    DialogKeys(DialogKeys const&) = delete;
    DialogKeys(DialogKeys&&) = delete;
    DialogKeys& operator=(DialogKeys const&) = delete;
    DialogKeys& operator=(DialogKeys&&) = delete;

    /**
     * @brief Call before the dialog opens, it asks what has the focus then. A dialog that replaces the one on screen
     *        keeps its answer.
     * @param escapeButton The button Escape stands for, nullopt when Escape does not close the dialog.
     */
    void opens(std::optional<Button> escapeButton);
    void closed();

    /**
     * @brief The line that says to hold the key, empty while a short press does.
     */
    Nui::ElementRenderer hint();

  private:
    struct Implementation;
    std::shared_ptr<Implementation> impl_;
};
