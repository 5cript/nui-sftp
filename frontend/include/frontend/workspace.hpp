#pragma once

#include <frontend/local_session.hpp>
#include <frontend/session_snapshot.hpp>
#include <ids/ids.hpp>
#include <persistence/state/session_options.hpp>
#include <persistence/state/ui_options.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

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
class CommandHistoryPanel;
class CommandSnippetsPanel;
class OperationQueue;

/**
 * @brief What a tab of the session area stands for, from the moment it opens until the user closes it. It owns the
 *        work that does not depend on a connection and shows one session at a time.
 *
 * The life of a workspace on a server:
 *  1. It opens with a Session, which connects.
 *  2. The connection is lost: the Session hands over to a LocalSession, see onConnectionLost().
 *  3. A ReconnectCycle opens a connection with a ProtoSession, see startAttempt().
 *  4. The LocalSession hands over to a new Session with that connection, see onReconnected(). Back to 2.
 *  5. The tab closes: shutdown() ends the session and everything the workspace still runs.
 * A local shell has a LocalSession from start to end.
 *
 * State that has to survive a lost connection belongs in here, where nothing has to carry it over. What a session
 * shows and builds anew goes into its SessionSnapshot.
 */
class Workspace
{
  public:
    /**
     * @brief What every workspace uses and none owns.
     */
    struct Services
    {
        Persistence::StateHolder* stateHolder = nullptr;
        FrontendEvents* events = nullptr;
        InputDialog* newItemAskDialog = nullptr;
        ConfirmDialog* confirmDialog = nullptr;
        FilePropertyDialog* filePropertyDialog = nullptr;
        ArchiveTransferDialog* archiveTransferDialog = nullptr;
        SnippetImportDialog* snippetImportDialog = nullptr;
        SnippetPresetsDialog* snippetPresetsDialog = nullptr;
        /** @brief The process global command store; commands executed in a session are recorded there. */
        CommandStoreClient* commandStoreClient = nullptr;
        /** @brief The documents open in the editor, a workspace shows those it owns. */
        Documents::DocumentStore* documentStore = nullptr;
    };

    struct Params
    {
        Services services{};
        int tabId = -1;
        std::string name{};
        /** @brief A direct connect is not in the settings, so its name is only a display name. */
        bool isDirectConnect = false;
        std::optional<std::string> layoutName{};
        bool visible = false;
        Persistence::SessionOptions sessionOptions{};
        Persistence::UiOptions uiOptions{};

        /** @brief Called once when the first session opened or failed to open, with the reason on failure. */
        std::function<void(bool success, std::string const& info)> onOpened{};
        /** @brief Removes the workspace from its owner. */
        std::function<void()> closeSelf{};
        /** @brief The user wants the tab closed: the owner asks about its unsaved documents, then removes it. */
        std::function<void()> requestClose{};
        /** @brief Whether a tab close may ask about its document now, see DocumentTabs::Params::mayAsk. */
        std::function<bool()> mayAsk{};
        /** @brief Gives the tab the desired title, with a number when another one has it, and returns it. */
        std::function<std::string(std::string const& desired)> takeTitle{};
    };

    /**
     * @brief What the sessions of the workspace found out about the server.
     */
    struct KnownServer
    {
        /** @brief The user on the server, empty until it is known. */
        std::string user{};
        /** @brief Whether its file system is open, or was when the connection was lost. */
        bool fileSystemIsOpen{false};
    };

    /**
     * @brief Makes the workspace without a session, open() adds that.
     */
    explicit Workspace(Params params);
    ~Workspace();
    Workspace(Workspace const&) = delete;
    Workspace(Workspace&&) = delete;
    Workspace& operator=(Workspace const&) = delete;
    Workspace& operator=(Workspace&&) = delete;

    /**
     * @brief Starts the first session. Called once the owner knows the workspace.
     */
    void open();

    Nui::ElementRenderer operator()();

    /**
     * @brief The tab closes: ends the session with all operations of the workspace. The workspace may be destroyed once
     *        @p onShutdown was called.
     */
    void shutdown(std::function<void()> onShutdown);

    /** @brief Whether shutdown() was called. */
    bool isClosing() const;

    /** @brief The session shown, nullptr while one takes the place of another. */
    LocalSession* session();

    int tabId() const;
    /** @brief The workspace as the backend knows it, its local operations belong to it. */
    Ids::WorkspaceId const& id() const;
    std::string const& name() const;
    /** @brief The name of the session in the settings, nothing for a direct connect. */
    std::optional<std::string> const& persistenceName() const;
    std::optional<std::string> const& layoutName() const;
    Services const& services() const;

    Nui::Observed<std::string> const& title() const;
    Nui::Observed<bool> const& isVisible() const;
    void visible(bool value);

    /* What its session uses. */

    OperationQueue& operationQueue();
    CommandHistoryPanel& commandHistoryPanel();
    CommandSnippetsPanel& commandSnippetsPanel();
    KnownServer& knownServer();

    void rename(std::string const& desired);
    void closeSelf();
    void requestClose();
    bool mayAsk() const;

    /**
     * @brief The connection of @p session is gone: a LocalSession takes its place, with everything it showed.
     */
    void onConnectionLost(LocalSession const& session);

    /** @brief The user wants the server back. */
    void reconnect();
    /** @brief The user gives up the reconnect under way. */
    void cancelReconnect();
    /** @brief The user does not want to wait for the next attempt. */
    void reconnectNow();

  private:
    /**
     * @brief Lets the session hand over to the one @p makeNext makes.
     */
    void replaceSession(std::function<std::unique_ptr<LocalSession>(SessionSnapshot snapshot)> const& makeNext);

    /**
     * @brief Takes the session off the page. It stays alive until destroyRetired().
     */
    void retireSession();

    /**
     * @brief Destroys the retired @p session, once nothing of it runs any more.
     */
    void destroyRetired(LocalSession const* session);

    /**
     * @brief Tries to reach the server with the options as the settings have them now.
     */
    void startAttempt();
    void onReconnected();

    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
