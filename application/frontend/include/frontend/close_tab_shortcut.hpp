#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>

/**
 * @brief Ctrl+W (Cmd+W on macOS) closes the current tab of the active session's dock, as its × does. Terminal tabs
 *        stay open, their shell keeps the key. Listens on the window while it lives.
 */
class CloseTabShortcut
{
  public:
    /**
     * @param activePanelId The id of the active session's dock panel, nothing without an active session.
     */
    explicit CloseTabShortcut(std::function<std::optional<std::string>()> activePanelId);
    ~CloseTabShortcut();
    CloseTabShortcut(CloseTabShortcut const&) = delete;
    CloseTabShortcut(CloseTabShortcut&&);
    CloseTabShortcut& operator=(CloseTabShortcut const&) = delete;
    CloseTabShortcut& operator=(CloseTabShortcut&&);

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
