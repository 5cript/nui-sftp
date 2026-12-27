#pragma once

#include <frontend/session_snapshot.hpp>
#include <ids/ids.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/ui_options.hpp>
#include <shared_data/dropped_item.hpp>

#include <nui-file-explorer/side.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace Persistence
{
    class StateHolder;
}
namespace Documents
{
    class DocumentStore;
}
struct FrontendEvents;
class InputDialog;
class ConfirmDialog;
class FilePropertyDialog;
class ArchiveTransferDialog;
class SnippetImportDialog;
class SnippetPresetsDialog;
class CommandStoreClient;
class FrontendSessionManager;
enum class EngineOpenResult;

/**
 * @brief A session on this machine: a local shell, or what is left of a session whose server is gone. It has nothing
 *        that reaches a server, Session adds that.
 *
 * A session never changes its kind. When the connection is lost its Session hands everything over to a new
 * LocalSession, which shows the same and keeps the local part going, and that hands it over to a new Session once the
 * server is back.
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
        /* Not owned, they outlive the session. */
        Persistence::StateHolder* stateHolder = nullptr;
        FrontendEvents* events = nullptr;
        InputDialog* newItemAskDialog = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        FilePropertyDialog* filePropertyDialog = nullptr;
        ArchiveTransferDialog* archiveTransferDialog = nullptr;
        SnippetImportDialog* snippetImportDialog = nullptr;
        SnippetPresetsDialog* snippetPresetsDialog = nullptr;
        /** @brief The process global command store; commands executed in this session are recorded there. */
        CommandStoreClient* commandStoreClient = nullptr;
        /** @brief The documents open in the editor, which the session shows those of its slot of. */
        Documents::DocumentStore* documentStore = nullptr;

        Persistence::SessionOptions sessionOptions{};
        Persistence::UiOptions uiOptions{};
        std::string initialName{};
        std::optional<std::string> layoutName{};
        /** @brief A direct connect is not in the settings, so its name is only a display name. */
        bool isDirectConnect = false;
        bool visible = false;
        int tabId = -1;

        /** @brief What the session this one replaces in its tab handed over. */
        std::optional<SessionSnapshot> resumeFromSnapshot{};

        /** @brief Removes this session from its owner. */
        std::function<void(LocalSession const*)> closeSelf{};
        /** @brief The user wants the session closed: the owner asks about its unsaved documents, then removes it. */
        std::function<void(LocalSession const*)> requestClose{};
        /** @brief Whether a tab close may ask about its document now, see DocumentTabs::Params::mayAsk. */
        std::function<bool()> mayAsk{};
        /** @brief Resolves a desired tab title against sibling sessions' titles. */
        std::function<std::string(LocalSession const* ptr, std::string const&)> disambiguateTitle{};
        /** @brief Called once when the session opened or failed to open, with the reason on failure. */
        std::function<void(bool success, std::string const& info)> onOpened{};

        /** @brief The connection of a Session is gone: the owner replaces it with a LocalSession. */
        std::function<void(LocalSession const*)> onConnectionLost{};
        /** @brief The user wants the server of a session without a connection back. */
        std::function<void(LocalSession const*)> requestReconnect{};
        /** @brief The user gives up the reconnect under way. */
        std::function<void(LocalSession const*)> onReconnectCancel{};
        /** @brief The user does not want to wait for the next attempt of the reconnect under way. */
        std::function<void(LocalSession const*)> onReconnectNow{};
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
     * @brief The tab closes: ends the session with all its operations, then calls @p onShutdown.
     */
    void shutdown(std::function<void()> onShutdown);

    /**
     * @brief Ends the session for the one that replaces it in its tab: what it shows leaves the screen, its local
     *        operations and shells go on for the next one.
     *
     * @param onEnded Called once the session may be destroyed, maybe before this returns.
     */
    SessionSnapshot handOver(std::function<void()> onEnded);

    std::string name() const;
    std::string layoutId() const;
    std::weak_ptr<Nui::Observed<std::string>> tabTitle() const;
    int tabId() const;
    void visible(bool value);
    bool visible() const;

    /**
     * @brief The id of its connection in the backend, nothing before it is connected and for a session without one.
     */
    virtual std::optional<Ids::SessionId> remoteSessionId() const;

    /** @brief The user a remote session logged in as, nothing for local sessions. */
    std::optional<LoginUser> loginUser() const;

    /** @brief The name of the session in the settings, nothing for a direct connect. */
    std::optional<std::string> persistenceName() const;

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
    void setReconnectUiAttempt(int attempt);
    /** @brief The seconds until the next attempt, 0 while it runs. */
    void setReconnectUiCountdown(int seconds);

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

    /** @brief Gives the tab the title @p desired, with a number when another session has it. */
    void rename(std::string const& desired);

    void closeSelf();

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
    void requestClose();
    void reconnect();

    std::unique_ptr<Implementation> impl_;
};
