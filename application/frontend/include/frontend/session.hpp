#pragma once

#include <frontend/local_session.hpp>

#include <memory>
#include <optional>
#include <string>

class ProtoSession;
class FileEngine;
class TerminalEngine;

/**
 * @brief A session on a server. It ends with its connection, see LocalSession.
 */
class Session : public LocalSession
{
  public:
    /**
     * @brief Connects to the server of the options in @p params.
     */
    explicit Session(Params params);

    /**
     * @brief Goes on with the connection @p proto opened, and with its options.
     */
    Session(Params params, std::unique_ptr<ProtoSession> proto);

    ~Session() override;
    Session(Session const&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session const&) = delete;
    Session& operator=(Session&&) = delete;

    std::optional<Ids::SessionId> remoteSessionId() const override;

  protected:
    void releaseServer() override;
    Nui::ElementRenderer dialogs() override;

  private:
    /**
     * @brief The connection is there: finds out who the user is, then enters the server as that user.
     */
    void onConnected();

    /**
     * @brief Shows the server as @p user sees it, for a resumed session as it was, and lets the interrupted operations
     *        go on.
     */
    void enterServer(std::string const& user);

    /**
     * @brief Opens the file system of the server and shows it in the explorer.
     *
     * @param isResumed Whether the session before this one had it open.
     */
    void openFileSystem(std::string const& user, bool isResumed);

    /**
     * @brief Lets the user open the file system from the explorer, for a session that does not open it by itself.
     */
    void offerFileSystem(std::string const& user);

    /**
     * @brief Shows the files of the server once its file system is open, or offers to try again.
     */
    void onFileSystemAnswer(std::string const& user, bool opened);

    void showRemoteDirectory(FileEngine& fileEngine, std::string const& user);
    void onConnectionLoss();

  private:
    struct ServerSide;
    std::unique_ptr<ServerSide> server_;
};
