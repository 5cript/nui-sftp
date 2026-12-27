#include <frontend/proto_session.hpp>

#include <frontend/terminal/executing_engine.hpp>
#include <frontend/terminal/remote_engine_factory.hpp>
#include <log/log.hpp>

#include <utility>
#include <variant>

struct ProtoSession::Implementation
{
    Persistence::SessionOptions sessionOptions;
    Persistence::UiOptions uiOptions;
    std::function<void(ProtoSession*)> onReady;
    std::function<void(ProtoSession*, std::string const&)> onFailed;
    std::function<void(ProtoSession*)> onLoginCancelled;
    Log::Toast failureToast;

    std::unique_ptr<FrontendSessionManager> frontendSessionManager;
    std::string engineNameCache;
    bool started{false};

    explicit Implementation(ProtoSession::Params params)
        : sessionOptions{std::move(params.sessionOptions)}
        , uiOptions{std::move(params.uiOptions)}
        , onReady{std::move(params.onReady)}
        , onFailed{std::move(params.onFailed)}
        , onLoginCancelled{std::move(params.onLoginCancelled)}
        , failureToast{params.failureToast}
    {}
};

ProtoSession::ProtoSession(Params params)
    : impl_{std::make_unique<Implementation>(params)}
{
    // Build the engine now so engineName() is valid even before start() runs.
    // onConnectionLoss is left unbound here: if the transport drops
    // between open() and adoption the probe fails cleanly via onOpen,
    // and after adoption Session::Session rebinds this.
    if (auto remoteEngine = makeRemoteTerminalEngine(impl_->sessionOptions, params.workspaceId, {}))
    {
        impl_->engineNameCache = remoteEngine->engineName();
        impl_->frontendSessionManager = std::make_unique<FrontendSessionManager>(
            std::move(remoteEngine),
            /*eagerAuxEngine=*/true
        );
    }
    else
    {
        impl_->frontendSessionManager = std::make_unique<FrontendSessionManager>(
            std::make_unique<ExecutingTerminalEngine>(ExecutingTerminalEngine::Settings{
                .onProcessChange = {},
            })
        );
        impl_->engineNameCache = "local";
    }
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(ProtoSession);

void ProtoSession::start()
{
    if (impl_->started)
    {
        Log::warn("ProtoSession::start called twice — ignored");
        return;
    }
    impl_->started = true;

    impl_->frontendSessionManager->open(
        [this](EngineOpenResult result, std::string const& info) {
            if (result == EngineOpenResult::Opened)
            {
                Log::info("ProtoSession: transport open succeeded");
                if (impl_->onReady)
                    impl_->onReady(this);
                return;
            }
            if (result == EngineOpenResult::LoginCancelled && impl_->onLoginCancelled)
            {
                Log::debug("ProtoSession: the login was cancelled");
                return impl_->onLoginCancelled(this);
            }
            Log::warn("ProtoSession: transport open failed: {}", info);
            if (impl_->onFailed)
                impl_->onFailed(this, info);
        },
        impl_->failureToast
    );
}

Persistence::SessionOptions ProtoSession::takeSessionOptions()
{
    return std::move(impl_->sessionOptions);
}

Persistence::UiOptions ProtoSession::takeUiOptions()
{
    return std::move(impl_->uiOptions);
}

std::unique_ptr<FrontendSessionManager> ProtoSession::takeFrontendSessionManager()
{
    return std::move(impl_->frontendSessionManager);
}

std::string ProtoSession::engineName() const
{
    return impl_->engineNameCache;
}
