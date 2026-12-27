#pragma once

#include <persistence/state/session_options.hpp>
#include <frontend/session_snapshot.hpp>
#include <frontend/test_injections.hpp>
#include <ids/ids.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/dom/element.hpp>

#include <nlohmann/json.hpp>

#include <roar/detail/pimpl_special_functions.hpp>

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Persistence
{
    class StateHolder;
}
class FrontendSessionManager;
class ConfirmDialog;
class TerminalPanel;
class FileExplorerPanel;
class OperationQueue;
class FileTrackingPanel;
class SessionOptions;
class CommandHistoryPanel;
class CommandSnippetsPanel;
class DocumentTabs;

/**
 * @brief The terminals of a replaced session that the session after it did not show yet.
 */
struct RestoredTerminals
{
    /** @brief The text of each terminal of the server, in the order of the layout. */
    std::deque<std::string> texts{};
    std::vector<LocalShellAdoption> localShells{};
};

/**
 * @brief What a layout is taken for. A layout the user saves has no documents, they belong to this run of the
 *        application. The snapshot of a reconnect keeps them in their place.
 */
enum class LayoutPurpose
{
    Saved,
    Snapshot
};

/**
 * @brief Orchestrates Session's Lumino layout: the "+" tab-add context menu,
 *        the ten panel factory/deleter closures, the DOM-host attach logic,
 *        and the layout-round-trip for saved / reconnect-resumed sessions.
 *        Also holds the "is this panel currently mounted" tracking for each
 *        single-instance panel (file explorer / operation queue / file
 *        tracking / session options) so rebuildTabAddMenu can flip menu
 *        entries between disabled and enabled.  Extracted from Session as
 *        part of the session.cpp refactor (Step 6).
 */
class SessionLayoutInitializer
{
  public:
    /**
     * @brief Wiring for SessionLayoutInitializer.  Heaviest Params struct in
     *        the session_components family this class sits at the top of
     *        the widget stack and needs pointers to every panel it mounts.
     */
    struct Params
    {
        Persistence::StateHolder* stateHolder = nullptr;
        ConfirmDialog* confirmDialog = nullptr;

        std::string sessionLayoutId;
        std::optional<std::string> layoutName;

        /** @brief Non-owning read for engine-type discrimination and saved layouts map. */
        Persistence::SessionOptions const* engineOptions = nullptr;

        /** @brief Non-owning reference to the Session's FSM observable. */
        Nui::Observed<std::unique_ptr<FrontendSessionManager>>* frontendSessionManager = nullptr;

        /** @brief Whether the session lost its server. The panel that needs it is dimmed and blocked then. */
        bool isDisconnected = false;

        /** @brief Non-owning pointers to the panels the layout mounts. */
        TerminalPanel* terminalPanel = nullptr;
        FileExplorerPanel* fileExplorerPanel = nullptr;
        OperationQueue* operationQueue = nullptr;
        FileTrackingPanel* fileTrackingPanel = nullptr;
        SessionOptions* sessionOptions = nullptr;
        CommandHistoryPanel* commandHistoryPanel = nullptr;
        CommandSnippetsPanel* commandSnippetsPanel = nullptr;
        DocumentTabs* documentTabs = nullptr;

        /**
         * @brief The terminals of the session this one replaces, which the factories show again in the order of the
         *        layout. Nothing for a session of its own.
         */
        RestoredTerminals* restoredTerminals = nullptr;

        /** @brief The layout of the session this one replaces, instead of the one named by layoutName. */
        std::optional<nlohmann::json> restoredLayout{};

        /** @brief What view() of that session returned. */
        nlohmann::json restoredView{};

        /** @brief Called when `contentPanelManager.addPanel(...)` returns false. */
        std::function<void()> onLayoutCreationFailed;

        /** @brief Called once the layout is in the content panel manager. Only a test build has it. */
        TEST_ONLY(std::function<void()> onLayoutAdded{};)
    };

    explicit SessionLayoutInitializer(Params params);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(SessionLayoutInitializer);

    /**
     * @brief Called from Session's operator()() when the DOM host attaches.
     *        Latches the host weak_ptr; if initialize() was already attempted
     *        before the host was available, replays it now.
     */
    void attachLayoutHost(std::weak_ptr<Nui::Dom::BasicElement> host);

    /**
     * @brief Drives the full layout bring-up: picks a layout, wires all ten
     *        Lumino factory/deleter closures, and calls addPanel.  Safe to
     *        call before the DOM host attaches (it'll defer itself).
     */
    void initialize();

    void closeMenus();

    /**
     * @brief The titles of the terminals and where the focus is, which the layout leaves out.
     */
    nlohmann::json view() const;

    /** @brief The channels of the terminals in the layout, in its order. A terminal without a channel has no id. */
    struct TerminalIds
    {
        std::vector<std::optional<Ids::ChannelId>> server{};
        std::vector<std::optional<Ids::ChannelId>> localShells{};
    };
    TerminalIds terminalIds() const;

    /** @brief Serialize the current Lumino layout. */
    std::optional<nlohmann::json> getLayout(LayoutPurpose purpose) const;

    /**
     * @brief Prepare to spawn a local-shell panel for the named saved shell.
     *        Routes the request through contentPanelManager; the actual
     *        process spawn happens when localShellFactory fires.
     */
    void openLocalShellChannel(std::string const& shellName);

    /** @brief Renders the "+" tab-add popup menu for Session::operator()(). */
    Nui::ElementRenderer tabAddMenuRenderer();

  private:
    struct Implementation;
    static void rebuildTabAddMenuInto(Implementation& impl);
    std::unique_ptr<Implementation> impl_;
};
