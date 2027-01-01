#pragma once

#include <frontend/file_explorer/side_origin.hpp>
#include <frontend/session_snapshot.hpp>
#include <ids/ids.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/ui_options.hpp>
#include <shared_data/dropped_item.hpp>

#include <nui-file-explorer/side.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

class Workspace;
class FrontendSessionManager;
enum class EngineOpenResult;

/**
 * @brief A session on this machine: a local shell, or what is left of a session whose server is gone. It has nothing
 *        that reaches a server, Session adds that.
 *
 * A session never changes its kind. When the connection is lost its Session hands over to a new LocalSession, which
 * shows the same, and that hands over to a new Session once the server is back. What goes on meanwhile belongs to the
 * Workspace, which owns the sessions.
 */
class LocalSession
{
  public:
    /**
     * @brief The user a remote session logs in as.
     */
    using LoginUser = std::variant<Persistence::SshUser, Persistence::FtpUser>;

    struct Params
    {
        /** @brief What the session belongs to, outlives it. */
        Workspace* workspace = nullptr;
        Persistence::SessionOptions sessionOptions{};
        Persistence::UiOptions uiOptions{};
        /** @brief What the session this one replaces handed over. */
        std::optional<SessionSnapshot> resumeFromSnapshot{};
        /** @brief Called once when the session opened or failed to open, with the reason on failure. */
        std::function<void(bool success, std::string const& info)> onOpened{};
    };

    /**
     * @brief Starts a local shell, or shows what the lost session of @p params handed over when its options are those
     *        of a server.
     */
    explicit LocalSession(Params params);
    virtual ~LocalSession();
    LocalSession(LocalSession const&) = delete;
    LocalSession(LocalSession&&) = delete;
    LocalSession& operator=(LocalSession const&) = delete;
    LocalSession& operator=(LocalSession&&) = delete;

    Nui::ElementRenderer operator()();

    /**
     * @brief The tab closes: ends the session, then calls @p onShutdown.
     */
    void shutdown(std::function<void()> onShutdown);

    /**
     * @brief Ends the session for the one that replaces it: what it shows leaves the screen, its local shells go on for
     *        the next one.
     *
     * @param onEnded Called once the session may be destroyed, maybe before this returns.
     */
    SessionSnapshot handOver(std::function<void()> onEnded);

    std::string layoutId() const;

    /** @brief Puts the keyboard focus into a terminal of the session. */
    void focusTerminal();

    /** @brief Lists the sides of the file explorer again that show files of @p origin. */
    void refreshShownSides(SideOrigin origin);

    /**
     * @brief The id of its connection in the backend, nothing before it is connected and for a session without one.
     */
    virtual std::optional<Ids::SessionId> remoteSessionId() const;

    /** @brief The user a remote session logged in as, nothing for local sessions. */
    std::optional<LoginUser> loginUser() const;

    /** @brief The options the session was opened with. */
    Persistence::SessionOptions const& engineOptions() const;

    /**
     * @brief The layout as the user saves it, without documents.
     */
    std::optional<nlohmann::json> getLayout() const;

    /**
     * @brief Brings the tab of the document @p id to the front.
     */
    void showDocument(Ids::DocumentId const& id);

    /**
     * @brief Whether the file explorer of this session has the side with that id.
     */
    bool hasSide(NuiFileExplorer::SideId const& side);

    /** @brief Handles files dropped from the desktop, see FileExplorerPanel::onDrop. */
    void onDrop(
        NuiFileExplorer::SideId const& targetSide,
        std::vector<SharedData::DroppedItem> entries,
        std::optional<std::string> const& subdir,
        NuiFileExplorer::DropAction suggested
    );

    /* The reconnect dialog of a session that lost its server, the others have none. */

    /** @brief Opens the dialog. The session has to be on the page. */
    void showConnectionLoss();
    /** @brief A reconnect is under way: the dialog counts its attempts and lets the user give it up. */
    void startReconnectUi();
    void stopReconnectUi();
    /** @brief The attempt that runs or comes next, @p wait is how long until then. */
    void showReconnectAttempt(int attempt, std::chrono::seconds wait);

  protected:
    struct ForServer
    {};

    /**
     * @brief Makes everything but an engine, the Session brings that.
     */
    LocalSession(Params params, ForServer);

    /**
     * @brief The session ends: nothing it keeps showing may ask for something of the server any more.
     */
    virtual void releaseServer();

    /** @brief The dialogs of this kind of session. */
    virtual Nui::ElementRenderer dialogs();

    /** @brief Runs the terminals of the session on @p manager. Called before any of them is made. */
    void useTerminals(std::unique_ptr<FrontendSessionManager> manager);

    /**
     * @brief Tells the owner whether the session opened. Tells the user why it did not and closes it.
     */
    bool reportOpened(EngineOpenResult result, std::string const& info);

    /** @brief Shows the panels, once the terminals can be used. */
    void showPanels();

    /** @brief Shows the home directory on the local sides that show none yet. */
    void openLocalFilesystem();

    /** @brief Shows the explorer as the session before this one had it. */
    void restoreExplorer();

    /** @brief Names @p user and the address of the server on the server's side of the explorer. */
    void showServerUser(std::string const& user);

    Workspace& workspace();
    Workspace const& workspace() const;

    struct Implementation;
    Implementation& implementation();
    Implementation const& implementation() const;

  private:
    enum class Kind : std::uint8_t
    {
        LocalShell,
        LostServer,
        Server
    };

    static Kind kindOf(Persistence::SessionOptions const& options);
    LocalSession(Kind kind, Params params);

    void startLocalShell();
    void showLostSession();

    /** @brief Takes the menus and questions of a session that leaves off the screen. */
    void closePopups();

    /** @brief Lets go of the server and the terminals, then calls @p onEnded. What the session shows is gone then. */
    void end(std::function<void()> onEnded);

    std::unique_ptr<Implementation> impl_;
};
