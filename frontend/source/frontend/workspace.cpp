#include <frontend/workspace.hpp>
#include <frontend/proto_session.hpp>
#include <frontend/reconnect_cycle.hpp>
#include <frontend/session.hpp>
#include <frontend/session_components/command_history_panel.hpp>
#include <frontend/session_components/command_snippets_panel.hpp>
#include <frontend/session_components/operation_queue.hpp>
#include <frontend/state_holder_with_dialog.hpp>
#include <log/log.hpp>
#include <shared_data/error_or_success.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/rpc_client.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <chrono>
#include <utility>
#include <variant>
#include <vector>

namespace
{
    /**
     * @brief A setTimeout of the browser that ends with this object.
     */
    class BrowserTimer
    {
      public:
        BrowserTimer(std::chrono::milliseconds delay, std::function<void()> callback)
            : handle_{Nui::val::global("setTimeout")(
                  Nui::bind(std::move(callback)),
                  Nui::val{static_cast<int>(delay.count())}
              )}
        {}
        ~BrowserTimer()
        {
            Nui::val::global("clearTimeout")(handle_);
        }
        BrowserTimer(BrowserTimer const&) = delete;
        BrowserTimer(BrowserTimer&&) = delete;
        BrowserTimer& operator=(BrowserTimer const&) = delete;
        BrowserTimer& operator=(BrowserTimer&&) = delete;

      private:
        Nui::val handle_;
    };

    /**
     * @brief The Workspace of the backend, which holds the local operations and the interrupted transfers. It is open
     *        as long as this object lives.
     */
    class BackendWorkspace
    {
      public:
        explicit BackendWorkspace(Ids::WorkspaceId id)
            : id_{std::move(id)}
        {
            call("Workspace::open");
        }
        ~BackendWorkspace()
        {
            call("Workspace::close");
        }
        BackendWorkspace(BackendWorkspace const&) = delete;
        BackendWorkspace(BackendWorkspace&&) = delete;
        BackendWorkspace& operator=(BackendWorkspace const&) = delete;
        BackendWorkspace& operator=(BackendWorkspace&&) = delete;

        void cancelLocalOperations() const
        {
            call("LocalOperationQueue::cancelAll");
        }

      private:
        void call(std::string const& name) const
        {
            Nui::RpcClient::callWithBackChannel(
                name,
                [name](SharedData::ErrorOrSuccess<> const& result)
                {
                    if (!result)
                        Log::error("{} failed: {}", name, *result.error);
                },
                id_
            );
        }

        Ids::WorkspaceId id_;
    };

    bool isLocalShell(Persistence::SessionOptions const& options)
    {
        return std::holds_alternative<Persistence::ExecutingSessionOptions>(options.engine);
    }

    ReconnectCycle::Limits reconnectLimitsOf(Persistence::SessionOptions const& options)
    {
        const auto limitsOf = [](auto const& server)
        {
            return ReconnectCycle::Limits{
                .maximumAttempts = server.maxReconnectAttempts,
                .maximumWait = std::chrono::milliseconds{server.maxReconnectBackoffMs},
            };
        };
        if (auto const* ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine))
            return limitsOf(*ssh);
        if (auto const* ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine))
            return limitsOf(*ftp);
        return {};
    }

    /**
     * @brief Makes @p user the one the remote session of @p options logs in as.
     */
    void selectLoginUser(Persistence::SessionOptions& options, LocalSession::LoginUser const& user)
    {
        auto* const ssh = std::get_if<Persistence::SshSessionOptions>(&options.engine);
        auto const* const sshUser = std::get_if<Persistence::SshUser>(&user);
        if (ssh && sshUser)
            return ssh->selectUserLike(*sshUser);
        auto* const ftp = std::get_if<Persistence::FtpSessionOptions>(&options.engine);
        auto const* const ftpUser = std::get_if<Persistence::FtpUser>(&user);
        if (ftp && ftpUser)
            ftp->selectUserLike(*ftpUser);
    }
}

struct Workspace::Implementation
{
    Services services;
    int tabId;
    Ids::WorkspaceId id{Ids::generateWorkspaceId()};
    /** @brief Before the operation queue, which calls it. */
    BackendWorkspace backend{id};
    std::string name;
    std::optional<std::string> persistenceName;
    std::optional<std::string> layoutName;
    Nui::Observed<std::string> title;
    Nui::Observed<bool> isVisible;
    KnownServer knownServer{};
    bool isClosing{false};

    std::function<void()> closeSelf;
    std::function<void()> requestClose;
    std::function<bool()> mayAsk;
    std::function<std::string(std::string const& desired)> takeTitle;

    /** @brief What the first session opens with, empty from then on. */
    std::optional<LocalSession::Params> firstSession{};

    /** @brief The options of the connection the reconnect tries to open. */
    Persistence::SessionOptions reconnectOptions{};
    std::unique_ptr<ProtoSession> candidate{};
    /** @brief Ends the callbacks of an attempt once it is dropped. */
    Utility::LifetimeToken attemptLifetime{};
    std::unique_ptr<ReconnectCycle> reconnectCycle{};

    OperationQueue operationQueue;
    CommandHistoryPanel commandHistoryPanel;
    CommandSnippetsPanel commandSnippetsPanel;

    /** @brief The sessions that left the page and end. They go once nothing of them is running any more. */
    std::vector<std::unique_ptr<LocalSession>> retired{};
    /** @brief After what the workspace owns, a session uses it until its end. */
    Nui::Observed<std::unique_ptr<LocalSession>> session{};

    Utility::LifetimeToken lifetime{};

    explicit Implementation(Params params)
        : services{params.services}
        , tabId{params.tabId}
        , name{std::move(params.name)}
        , persistenceName{params.isDirectConnect ? std::nullopt : std::optional{this->name}}
        , layoutName{std::move(params.layoutName)}
        , title{this->name}
        , isVisible{params.visible}
        , closeSelf{std::move(params.closeSelf)}
        , requestClose{std::move(params.requestClose)}
        , mayAsk{std::move(params.mayAsk)}
        , takeTitle{std::move(params.takeTitle)}
        , operationQueue{OperationQueue::Params{
              .stateHolder = services.stateHolder,
              .events = services.events,
              .workspaceId = id,
              .persistenceSessionName = this->persistenceName,
              .queueOptions = params.sessionOptions.queueOptions.value(),
              .startsPaused = !isLocalShell(params.sessionOptions) &&
                  params.sessionOptions.queueOptions.value().startInPausedState.value_or(true),
              .confirmDialog = services.confirmDialog,
              .refreshSides =
                  [this](SideOrigin origin)
              {
                  if (auto* const shown = session.value().get())
                      shown->refreshShownSides(origin);
              },
          }}
        , commandHistoryPanel{services.commandStoreClient, services.events, services.confirmDialog}
        , commandSnippetsPanel{
              services.commandStoreClient,
              services.events,
              services.confirmDialog,
              services.snippetImportDialog,
              services.snippetPresetsDialog
          }
    {}
};

Workspace::Workspace(Params params)
    : impl_{std::make_unique<Implementation>(params)}
{
    impl_->firstSession = LocalSession::Params{
        .workspace = this,
        .sessionOptions = std::move(params.sessionOptions),
        .uiOptions = std::move(params.uiOptions),
        .resumeFromSnapshot = std::nullopt,
        .onOpened = std::move(params.onOpened),
    };
    impl_->reconnectCycle = std::make_unique<ReconnectCycle>(ReconnectCycle::Params{
        .startTimer =
            [](std::chrono::milliseconds delay, std::function<void()> callback)
        {
            return std::make_shared<BrowserTimer>(delay, std::move(callback));
        },
        .startAttempt =
            [this]()
        {
            startAttempt();
        },
        .dropAttempt =
            [this]()
        {
            impl_->attemptLifetime.renew();
            impl_->candidate.reset();
        },
        .onProgress =
            [this](int attempt, std::chrono::seconds wait)
        {
            if (auto* const lost = session())
                lost->showReconnectAttempt(attempt, wait);
        },
        .onGivenUp =
            [this]()
        {
            // The user can start another cycle.
            if (auto* const lost = session())
                lost->stopReconnectUi();
        },
    });
}

Workspace::~Workspace() = default;

void Workspace::open()
{
    auto params = std::exchange(impl_->firstSession, std::nullopt);
    if (!params)
        return Log::error("The workspace '{}' was opened twice", impl_->name);
    if (isLocalShell(params->sessionOptions))
        impl_->session = std::make_unique<LocalSession>(*std::move(params));
    else
        impl_->session = std::make_unique<Session>(*std::move(params));
}

void Workspace::onConnectionLost(LocalSession const& session)
{
    if (impl_->isClosing || &session != impl_->session.value().get())
        return Log::info("A session that ends lost its connection");

    LocalSession::Params params{
        .workspace = this,
        .sessionOptions = session.engineOptions(),
        .uiOptions = impl_->services.stateHolder->stateCache().uiOptions,
    };
    replaceSession(
        [&params](SessionSnapshot snapshot)
        {
            params.resumeFromSnapshot = std::move(snapshot);
            return std::make_unique<LocalSession>(std::move(params));
        }
    );
    this->session()->showConnectionLoss();
}

void Workspace::reconnect()
{
    if (impl_->isClosing || impl_->reconnectCycle->isActive())
        return Log::warn("The workspace '{}' is not reconnected, it closes or reconnects already", impl_->name);
    if (auto* const lost = session())
        lost->startReconnectUi();
    impl_->reconnectCycle->start();
}

void Workspace::cancelReconnect()
{
    impl_->reconnectCycle->stop();
}

void Workspace::reconnectNow()
{
    impl_->reconnectCycle->tryNow();
}

void Workspace::startAttempt()
{
    impl_->attemptLifetime.renew();
    impl_->candidate.reset();
    loadState(
        *impl_->services.stateHolder,
        impl_->services.confirmDialog,
        impl_->attemptLifetime.guarded(
            [this](bool success, Persistence::State const& state)
            {
                auto const* const lost = session();
                if (!success || !lost)
                {
                    Log::error("The settings to reconnect '{}' could not be loaded", impl_->name);
                    return cancelReconnect();
                }
                // A direct connect is not in the settings. The others take changes of them since the last attempt.
                impl_->reconnectOptions = lost->engineOptions();
                if (impl_->persistenceName)
                {
                    const auto saved = state.sessions.find(*impl_->persistenceName);
                    if (saved == state.sessions.end())
                    {
                        Log::error("The session '{}' is no longer in the settings, it is not reconnected", impl_->name);
                        return cancelReconnect();
                    }
                    impl_->reconnectOptions = saved->second;
                }
                if (const auto user = lost->loginUser())
                    selectLoginUser(impl_->reconnectOptions, *user);

                const auto limits = reconnectLimitsOf(impl_->reconnectOptions);
                impl_->candidate = std::make_unique<ProtoSession>(ProtoSession::Params{
                    .workspaceId = impl_->id,
                    .sessionOptions = impl_->reconnectOptions,
                    .uiOptions = state.uiOptions,
                    .onReady =
                        [this](ProtoSession*)
                    {
                        onReconnected();
                    },
                    .onFailed =
                        [this, limits](ProtoSession*, std::string const& info)
                    {
                        Log::warn("The workspace '{}' could not reconnect: {}", impl_->name, info);
                        impl_->reconnectCycle->failed(limits);
                    },
                    // The next attempt would ask for the password again.
                    .onLoginCancelled =
                        [this](ProtoSession*)
                    {
                        cancelReconnect();
                    },
                    // A failure that is retried shows in the lost-connection overlay, the last one also as a toast.
                    .failureToast =
                        impl_->reconnectCycle->isLastAttempt(limits) ? Log::Toast::Show : Log::Toast::Skip,
                });
                impl_->candidate->start();
            }
        ),
        language->get("sessionArea", "cannotReconnectSession")
    );
}

void Workspace::onReconnected()
{
    auto proto = std::move(impl_->candidate);
    impl_->reconnectCycle->succeeded();
    if (!proto || !session())
        return Log::error("The workspace '{}' reconnected without a session to continue", impl_->name);

    impl_->operationQueue.livePageSize(impl_->reconnectOptions.queueOptions.value());
    replaceSession(
        [this, &proto](SessionSnapshot snapshot)
        {
            LocalSession::Params params{.workspace = this, .resumeFromSnapshot = std::move(snapshot)};
            return std::make_unique<Session>(std::move(params), std::move(proto));
        }
    );
}

void Workspace::replaceSession(
    std::function<std::unique_ptr<LocalSession>(SessionSnapshot snapshot)> const& makeNext
)
{
    auto* const leaving = session();
    auto snapshot = leaving->handOver(impl_->lifetime.guarded(
        [this, leaving]()
        {
            destroyRetired(leaving);
        }
    ));
    retireSession();
    impl_->session = makeNext(std::move(snapshot));
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void Workspace::retireSession()
{
    impl_->retired.push_back(std::move(impl_->session.value()));
    impl_->session.modifyNow();
}

void Workspace::destroyRetired(LocalSession const* session)
{
    // The session itself may be on the call stack.
    std::function<void()> destroy = impl_->lifetime.guarded(
        [this, session]()
        {
            std::erase_if(
                impl_->retired,
                [session](std::unique_ptr<LocalSession> const& candidate)
                {
                    return candidate.get() == session;
                }
            );
        }
    );
    Nui::val::global("setTimeout")(Nui::bind(std::move(destroy)), Nui::val{0});
}

void Workspace::shutdown(std::function<void()> onShutdown)
{
    impl_->isClosing = true;
    // One that comes through during the shutdown would replace the session.
    impl_->reconnectCycle->stop();
    // At once. What the server still starts for a synchronization until it is gone ends with the backend's workspace.
    impl_->backend.cancelLocalOperations();
    auto* const shown = session();
    if (!shown)
        return onShutdown();
    shown->shutdown(
        [this, onShutdown = std::move(onShutdown)]()
        {
            retireSession();
            onShutdown();
        }
    );
}

bool Workspace::isClosing() const
{
    return impl_->isClosing;
}

LocalSession* Workspace::session()
{
    return impl_->session.value().get();
}

int Workspace::tabId() const
{
    return impl_->tabId;
}

Ids::WorkspaceId const& Workspace::id() const
{
    return impl_->id;
}

std::string const& Workspace::name() const
{
    return impl_->name;
}

std::optional<std::string> const& Workspace::persistenceName() const
{
    return impl_->persistenceName;
}

std::optional<std::string> const& Workspace::layoutName() const
{
    return impl_->layoutName;
}

Workspace::Services const& Workspace::services() const
{
    return impl_->services;
}

Nui::Observed<std::string> const& Workspace::title() const
{
    return impl_->title;
}

Nui::Observed<bool> const& Workspace::isVisible() const
{
    return impl_->isVisible;
}

void Workspace::visible(bool value)
{
    impl_->isVisible = value;
    Nui::globalEventContext.executeActiveEventsImmediately();
    if (auto* const shown = session(); shown && value)
        shown->focusTerminal();
}

OperationQueue& Workspace::operationQueue()
{
    return impl_->operationQueue;
}

CommandHistoryPanel& Workspace::commandHistoryPanel()
{
    return impl_->commandHistoryPanel;
}

CommandSnippetsPanel& Workspace::commandSnippetsPanel()
{
    return impl_->commandSnippetsPanel;
}

Workspace::KnownServer& Workspace::knownServer()
{
    return impl_->knownServer;
}

void Workspace::rename(std::string const& desired)
{
    impl_->title = impl_->takeTitle(desired);
}

void Workspace::closeSelf()
{
    impl_->closeSelf();
}

void Workspace::requestClose()
{
    impl_->requestClose();
}

bool Workspace::mayAsk() const
{
    return impl_->mayAsk();
}

Nui::ElementRenderer Workspace::operator()()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div; // because of the global div.

    // clang-format off
    return div{
        class_ = "workspace"
    }(
        observe(impl_->session),
        [this]() -> Nui::ElementRenderer {
            auto* const shown = session();
            return shown ? (*shown)() : Nui::nil();
        }
    );
    // clang-format on
}
