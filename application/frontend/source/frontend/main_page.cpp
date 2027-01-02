
#include <frontend/main_page.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/sidebar.hpp>
#include <frontend/toolbar.hpp>
#include <frontend/classes.hpp>
#include <frontend/session_area.hpp>
#include <frontend/settings.hpp>
#include <frontend/licenses.hpp>
#include <utility/language.hpp>
#include <frontend/dialog/certificate_trust_prompter.hpp>
#include <frontend/dialog/host_key_prompter.hpp>
#include <frontend/dialog/password_prompter.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/archive_transfer_dialog.hpp>
#include <frontend/dialog/direct_connect_dialog.hpp>
#include <frontend/dialog/new_session_dialog.hpp>
#include <frontend/onboarding/onboarding.hpp>
#include <frontend/command_store/command_store_client.hpp>
#include <frontend/notifications.hpp>
#include <frontend/notification_center.hpp>
#include <frontend/notification_log.hpp>
#include <frontend/persistence_load_warnings.hpp>
#include <log/log.hpp>
#include <nui/event_system/listen.hpp>

#include <nui/frontend/api/timer.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/rpc_client.hpp>

#include <cstddef>
#include <string>

namespace
{
    void applyPanelTitles()
    {
        auto titles = Nui::val::object();
        titles.set("terminal", language->get("sessionFrontend", "terminal"));
        titles.set("fileExplorer", language->get("sessionFrontend", "fileExplorer"));
        titles.set("fileTracking", language->get("sessionFrontend", "fileTracking"));
        titles.set("operationQueue", language->get("sessionFrontend", "operationQueue"));
        titles.set("sessionOptions", language->get("sessionFrontend", "sessionOptions"));
        titles.set("commandHistory", language->get("sessionFrontend", "commandHistory"));
        titles.set("commandSnippets", language->get("sessionFrontend", "commandSnippets"));
        Nui::val::global("contentPanelManager").call<void>("setPanelTitles", titles);
    }
}

struct MainPage::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    ConfirmDialog confirmDialog;
    InputDialog newItemAskDialog;
    FilePropertyDialog filePropertyDialog;
    ArchiveTransferDialog archiveTransferDialog;
    DirectConnectDialog directConnectDialog;
    NewSessionDialog newSessionDialog;
    PasswordPrompter prompter;
    CertificateTrustPrompter trustPrompter;
    HostKeyPrompter hostKeyPrompter;
    MultiInputDialog multiInputDialog;
    Sidebar sidebar;
    NotificationCenter notificationCenter;
    Toolbar toolbar;
    /// One store client for the whole process; every session records into it and both command panels
    /// read from it.
    CommandStoreClient commandStoreClient;
    SnippetImportDialog snippetImportDialog;
    SnippetPresetsDialog snippetPresetsDialog;
    /** @brief Outlives the sessions, which only show its documents. */
    Documents::DocumentStore documentStore;
    SessionArea sessionArea;
    Settings settings;
    Licenses licenses;
    Frontend::Onboarding onboarding;
    Nui::Observed<bool> darkMode;
    Nui::TimerHandle setupWait;
    NotificationLog notificationLog;
    LanguageChangeListener panelTitlesListener{};
    /** @brief Only registered with dev tools, see static/source/automation.js. */
    Nui::RpcClient::AutoUnregister automationConnectUnregister{};
    /** @brief The backend asks before the window closes, see AppClose. */
    Nui::RpcClient::AutoUnregister appCloseUnregister{};
    /** @brief The close requests the backend sent, counted in the log. */
    unsigned closeRequests{0u};
    /** @brief Hands the editor settings to the document store after each change of the settings. */
    Nui::ListenRemover<decltype(FrontendEvents::onSettingsChanged)> editorOptionsListener{};

    Implementation(Persistence::StateHolder* stateHolder, FrontendEvents* events, ThemeController& themeController)
        : stateHolder{stateHolder}
        , events{events}
        , confirmDialog{"ConfirmDialog", *stateHolder}
        , newItemAskDialog{"AskDialog"}
        , filePropertyDialog{"FilePropertyDialog"}
        , archiveTransferDialog{"ArchiveTransferDialog"}
        , directConnectDialog{"DirectConnectDialog", stateHolder}
        , newSessionDialog{"NewSessionDialog"}
        , prompter{}
        , trustPrompter{}
        , hostKeyPrompter{}
        , multiInputDialog{"MultiInputDialog"}
        , sidebar{stateHolder, events}
        , notificationCenter{events}
        , toolbar{stateHolder, events, &confirmDialog, &directConnectDialog, &newItemAskDialog, themeController}
        , commandStoreClient{}
        , snippetImportDialog{"SnippetImportDialog", &commandStoreClient}
        , snippetPresetsDialog{"SnippetPresetsDialog", &commandStoreClient, &snippetImportDialog}
        , sessionArea{stateHolder, events, &newItemAskDialog, &confirmDialog, &filePropertyDialog, &archiveTransferDialog, &snippetImportDialog, &snippetPresetsDialog, &toolbar, &commandStoreClient, &documentStore}
        , settings{stateHolder, events, [this](Persistence::TerminalEngineType type) -> std::optional<nlohmann::json> {
            LocalSession* session = sessionArea.getActiveSession();
            if (!session || session->engineOptions().type != type)
                return std::nullopt;
            return session->getLayout();
        }, newItemAskDialog, confirmDialog, multiInputDialog, newSessionDialog}
        , licenses{events}
        , onboarding{stateHolder, events}
        , darkMode{true}
        , setupWait{}
        , notificationLog{events, &notificationCenter}
    {
        Log::info("MainPage::Implementation()");
        toolbar.sessionArea(sessionArea);
        toolbar.settings(settings);
        toolbar.notificationCenter(notificationCenter);
        Notifications::attach(&notificationCenter);
        commandStoreClient.setOnError(&Notifications::error);
        documentStore.editorOptions(stateHolder->stateCache().editorOptions);
        editorOptionsListener = Nui::smartListen(
            events->onSettingsChanged,
            [this](auto const&)
            {
                documentStore.editorOptions(this->stateHolder->stateCache().editorOptions);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
    }

    ~Implementation()
    {
        Log::info("MainPage::~Implementation()");
        Notifications::attach(nullptr);
    }

    /**
     * @brief Lets nuiAutomation.connect open a saved session by name, for smoke tests over CDP.
     */
    void registerAutomation()
    {
        automationConnectUnregister = Nui::RpcClient::autoRegisterFunction(
            "Automation::connect",
            [this](Nui::val request)
            {
                const auto id = request["id"].as<std::string>();
                const auto name = request["name"].as<std::string>();
                const auto userIndex = static_cast<std::size_t>(request["userIndex"].as<unsigned int>());
                Log::info("Automation: connecting to '{}' as user {}", name, userIndex);
                sessionArea.addSession(
                    name,
                    userIndex,
                    [id](bool success, std::string const& info)
                    {
                        Nui::val::global("nuiAutomation").call<void>("settle", id, success, info);
                    }
                );
            }
        );
    }

    /**
     * @brief Answers the backend's close requests: asks about the unsaved documents, then lets the app end.
     */
    void registerAppClose()
    {
        appCloseUnregister = Nui::RpcClient::autoRegisterFunction(
            "AppClose::closeRequested",
            [this]()
            {
                Log::info("The window asks to close (request {})", ++closeRequests);
                Nui::RpcClient::call("AppClose::asking");
                sessionArea.requestAppClose(
                    []()
                    {
                        Nui::RpcClient::call("AppClose::close");
                    }
                );
            }
        );
        Nui::RpcClient::call("AppClose::attach");
    }
};

MainPage::MainPage(Persistence::StateHolder* stateHolder, FrontendEvents* events, ThemeController& themeController)
    : impl_{std::make_unique<Implementation>(stateHolder, events, themeController)}
{
    Log::info("MainPage::MainPage()");
}

void MainPage::onSetupComplete()
{
    Log::info("Setup is complete.");
    // The watches and documents of a frontend that loaded before this one (a reload) are not shown anywhere any more.
    impl_->documentStore.reset();
    impl_->registerAppClose();
    Nui::RpcClient::callWithBackChannel(
        "FileTracker::stopAll",
        [](Nui::val response)
        {
            if (!response.hasOwnProperty("success") || !response["success"].as<bool>())
                Log::error("FileTracker::stopAll failed");
        }
    );
    Nui::RpcClient::callWithBackChannel(
        "Main::getDevToolsEnabled",
        [this](Nui::val response)
        {
            if (response.hasOwnProperty("enabled") && response["enabled"].as<bool>())
                impl_->registerAutomation();
        }
    );
    applyPanelTitles();
    impl_->panelTitlesListener = language->listenToLanguageChange(
        [](std::string const&)
        {
            applyPanelTitles();
        }
    );
    Nui::RpcClient::callWithBackChannel(
        "Main::getVersion",
        [this](Nui::val response)
        {
            impl_->events->appVersion = AppVersion{
                .version = response["version"].as<std::string>(),
                .gitTag = response["gitTag"].as<std::string>(),
                .gitBranch = response["gitBranch"].as<std::string>(),
                .browserEngine = response.hasOwnProperty("browserEngine") ? response["browserEngine"].as<std::string>()
                                                                          : std::string{},
            };
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
    Nui::RpcClient::callWithBackChannel(
        "Main::getInitialPersistenceLoadWarning",
        [this](Nui::val response)
        {
            auto showPersistenceWarning = [this, response]()
            {
                const auto warnings = response.hasOwnProperty("warnings")
                    ? Persistence::parseLoadWarnings(response["warnings"])
                    : Persistence::LoadWarnings{};
                if (warnings.empty())
                {
                    impl_->onboarding.maybeStart();
                    return;
                }
                if (!impl_->stateHolder->stateCache().uiOptions.onboardingCompleted)
                {
                    impl_->onboarding.maybeStart();
                    return;
                }
                impl_->confirmDialog.open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                    .headerText = language->get("persistence", "warningLoadingState"),
                    .text = fmt::format(
                        fmt::runtime(language->get("persistence", "loadedWithWarnings")), formatLoadWarnings(warnings)
                    ),
                    .buttons = ConfirmDialog::Button::Ok,
                    .neverShowAgainId = "persistenceLoadWarning",
                    .onClose = [this](auto)
                    {
                        impl_->onboarding.maybeStart();
                    },
                });
            };

            if (response.hasOwnProperty("isRoot") && response["isRoot"].as<bool>())
            {
                impl_->confirmDialog.open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("rootWarning", "header"),
                    .text = language->get("rootWarning", "text"),
                    .buttons = ConfirmDialog::Button::Ok,
                    .onClose = [showPersistenceWarning](auto)
                    {
                        showPersistenceWarning();
                    },
                });
                return;
            }

            showPersistenceWarning();
        }
    );
    impl_->settings.prepareWhenIdle();
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(MainPage);

Nui::ElementRenderer MainPage::render()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div; // because of the global div.

    Log::info("MainPage::render()");
    Nui::ScopeExit onLeaveRender(
        []() noexcept
        {
            Log::info("MainPage::render() complete");
        }
    );

    // clang-format off
    return div{
        class_ = "main-page-wrap"
    }(
        impl_->newItemAskDialog(),
        impl_->prompter.dialog(),
        impl_->trustPrompter.dialog(),
        impl_->hostKeyPrompter.dialog(),
        impl_->confirmDialog(),
        impl_->filePropertyDialog(),
        impl_->archiveTransferDialog(),
        impl_->snippetImportDialog(),
        impl_->snippetPresetsDialog(),
        impl_->directConnectDialog(),
        impl_->newSessionDialog(),
        impl_->multiInputDialog(),
        impl_->settings(),
        impl_->licenses(),
        impl_->notificationLog(),
        impl_->notificationCenter.toasts(),
        div{
            class_ = "main-page",
        }(
            impl_->toolbar(),
            impl_->sessionArea()
        )
    );
    // clang-format on
}
