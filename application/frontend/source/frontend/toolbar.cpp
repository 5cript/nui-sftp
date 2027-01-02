#include <frontend/toolbar.hpp>
#include <frontend/test_injections.hpp>
#include <frontend/classes.hpp>
#include <frontend/session_area.hpp>
#include <frontend/local_session.hpp>
#include <frontend/settings.hpp>
#include <frontend/notification_center.hpp>
#include <frontend/state_holder_with_dialog.hpp>
#include <frontend/events/frontend_events.hpp>
#include <frontend/dialog/direct_connect_dialog.hpp>
#include <frontend/settings/ssh_user_settings.hpp>
#include <frontend/settings/ftp_user_settings.hpp>
#include <utility/algorithm/case_convert.hpp>
#include <utility/language.hpp>
#include <log/log.hpp>
#include <events/app_event_context.hpp>
#include <constants/layouts.hpp>

#include <script-nui-components/select.hpp>
#include <script-nui-components/button.hpp>
#include <script-nui-components/style_variant.hpp>

#include <frontend/onboarding/onboarding.hpp>

#include <frontend/brand_mark.hpp>
#include <frontend/svgs/add.hpp>
#include <frontend/svgs/decline.hpp>
#include <frontend/svgs/delete.hpp>
#include <frontend/svgs/settings.hpp>
#include <ui5-sap-icons/icons/light-mode.hpp>
#include <ui5-sap-icons/icons/dark-mode.hpp>
#include <ui5-sap-icons/icons/connected.hpp>
#include <ui5-sap-icons/icons/begin.hpp>
#include <ui5-sap-icons/icons/signature.hpp>
#include <ui5-sap-icons/icons/bell.hpp>
#include <ui5-sap-icons/icons/save.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>

#include <algorithm>
#include <numeric>

namespace
{
    /**
     * @brief The text that asks for the name of a layout saved for every session of @p type.
     */
    std::string saveLayoutPromptOf(Persistence::TerminalEngineType type)
    {
        switch (type)
        {
            case Persistence::TerminalEngineType::shell:
                return language->get("toolbar", "saveLayoutForShell");
            case Persistence::TerminalEngineType::ftp:
                return language->get("toolbar", "saveLayoutForFtp");
            case Persistence::TerminalEngineType::ssh:
                return language->get("toolbar", "saveLayoutForSsh");
        }
        return language->get("toolbar", "saveLayoutForSsh");
    }

    /**
     * @brief The server the toolbar selects after the servers were loaded.
     *
     * @param servers The servers of the settings in the order of the toolbar.
     * @param previous The server that was selected so far.
     * @return @p previous if it is still among the servers, otherwise the first server, empty if there is none.
     */
    std::string serverToSelect(std::vector<std::string> const& servers, std::string const& previous)
    {
        if (servers.empty())
            return {};
        if (std::ranges::contains(servers, previous))
            return previous;
        return servers.front();
    }
}

struct Toolbar::Implementation
{
    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    SessionArea* sessionArea;
    Settings* settings{nullptr};
    NotificationCenter* notificationCenter{nullptr};
    ConfirmDialog* confirmDialog;
    DirectConnectDialog* directConnectDialog;
    InputDialog* inputDialog;
    ThemeController* themeController;
    Nui::Observed<std::string> activeTerminalEngine{};
    Nui::Observed<std::string> selectedLayout{};
    Nui::Observed<std::vector<std::string>> terminalEngines;
    Nui::Observed<std::vector<std::string>> layouts;
    Nui::Observed<std::size_t> selectedUser{0u};
    Nui::Observed<std::vector<std::size_t>> userIndices;
    std::vector<std::string> userLabels;
    // How often the servers of the settings were put into the server select: after the start and after every change
    // of the settings.
    TEST_ONLY(Nui::Observed<std::size_t> serverLoads{0u};)

    Nui::ListenRemover<decltype(FrontendEvents::onSettingsChanged)> settingsChangedListener;
    Nui::ListenRemover<decltype(activeTerminalEngine)> serverChangedListener;
    LanguageChangeListener languageListener;

    Implementation(
        Persistence::StateHolder* stateHolder,
        FrontendEvents* events,
        ConfirmDialog* confirmDialog,
        DirectConnectDialog* directConnectDialog,
        InputDialog* inputDialog,
        ThemeController& themeController
    )
        : stateHolder{stateHolder}
        , events{events}
        , confirmDialog{confirmDialog}
        , directConnectDialog{directConnectDialog}
        , inputDialog{inputDialog}
        , themeController{&themeController}
        , terminalEngines{}
        , layouts{}
        , serverChangedListener{Nui::smartListen(
              activeTerminalEngine,
              [this](std::string const&)
              {
                  reloadUsers();
                  reloadLayouts();
                  Nui::globalEventContext.executeActiveEventsImmediately();
              }
          )}
    {
        Log::info("Toolbar::Implementation()");
    }

    /**
     * @brief Loads the servers of the settings into the server select. The selected server stays if the settings
     * still have it, otherwise the first one is selected.
     */
    void updateSessionsList();
    /**
     * @brief Loads the users of the selected server and picks its default user.
     */
    void reloadUsers();
    /**
     * @brief Names the users of the selected server in the current language, keeping the picked one.
     */
    void loadUserLabels();
    /**
     * @brief Loads the users and layouts of the selected server after its settings may have changed. The picked user
     * and the selected layout stay where the server still has them.
     */
    void refreshSelectedServer();
    /**
     * @brief Loads the layouts of the type of the selected server. The selected layout stays if that type has a
     * layout of its name, otherwise the default layout is selected.
     */
    void reloadLayouts();
    /**
     * @brief Names a layout in the dropdown, the default layout in the current language.
     *
     * @param name The layout name as stored, Constants::defaultLayoutName for the default layout.
     */
    std::string layoutLabel(std::string const& name) const;
    /**
     * @brief The type of the server selected in the toolbar, nothing if it is not in the settings.
     */
    std::optional<Persistence::TerminalEngineType> selectedServerType() const;
    /**
     * @brief Tells the user that the settings could not be saved.
     *
     * @param error The error the state holder reported.
     */
    void showSaveError(std::string const& error);
    Nui::ElementRenderer notificationsButton();
    Nui::ElementRenderer userSelect();
};

void Toolbar::Implementation::updateSessionsList()
{
    loadState(
        *stateHolder,
        confirmDialog,
        [this](bool success, Persistence::State const& state)
        {
            if (!success)
                return;

            std::vector<std::pair<std::string, std::string /*orderby*/>> enginesUnordered;
            for (auto const& [name, engine] : state.sessions)
                enginesUnordered.push_back({name, engine.orderBy.value_or(name)});

            // Stable, servers that sort alike stay in the order of their names.
            std::ranges::stable_sort(
                enginesUnordered,
                [](auto const& lhs, auto const& rhs)
                {
                    return Utility::Algorithm::caseInsensitiveCompare(lhs.second, rhs.second) < 0;
                }
            );

            std::vector<std::string> engines;
            for (auto const& [name, _] : enginesUnordered)
                engines.push_back(name);

            Log::info("Updating terminal engines list.");
            const auto selected = serverToSelect(engines, activeTerminalEngine.value());
            if (terminalEngines.value() != engines)
                terminalEngines = std::move(engines);
            if (selected == activeTerminalEngine.value())
                refreshSelectedServer();
            else
                activeTerminalEngine = selected;
            TEST_ONLY(serverLoads = serverLoads.value() + 1u;)
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
}

Toolbar::Toolbar(
    Persistence::StateHolder* stateHolder,
    FrontendEvents* events,
    ConfirmDialog* confirmDialog,
    DirectConnectDialog* directConnectDialog,
    InputDialog* inputDialog,
    ThemeController& themeController
)
    : impl_(std::make_unique<Implementation>(
          stateHolder,
          events,
          confirmDialog,
          directConnectDialog,
          inputDialog,
          themeController
      ))
{
    Log::info("Toolbar::Toolbar");
    impl_->updateSessionsList();

    impl_->languageListener = language->listenToLanguageChange(
        [this](std::string const&)
        {
            impl_->loadUserLabels();
            impl_->layouts.modifyNow();
            impl_->selectedLayout.modifyNow();
        }
    );

    impl_->settingsChangedListener = Nui::smartListen(
        impl_->events->onSettingsChanged,
        [this](auto const&)
        {
            impl_->updateSessionsList();
        }
    );
}

void Toolbar::Implementation::reloadUsers()
{
    selectedUser = 0u;
    loadUserLabels();
}

void Toolbar::Implementation::loadUserLabels()
{
    std::vector<std::string> labels;
    if (const auto iter = stateHolder->stateCache().sessions.find(activeTerminalEngine.value());
        iter != stateHolder->stateCache().sessions.end())
    {
        if (const auto* ssh = std::get_if<Persistence::SshSessionOptions>(&iter->second.engine))
        {
            for (auto const& user : ssh->users)
                labels.push_back(sshUserLabel(user));
        }
        else if (const auto* ftp = std::get_if<Persistence::FtpSessionOptions>(&iter->second.engine))
        {
            for (auto const& user : ftp->users)
                labels.push_back(ftpUserLabel(user));
        }
    }
    if (labels == userLabels)
        return;
    userLabels = std::move(labels);

    std::vector<std::size_t> indices(userLabels.size());
    std::iota(indices.begin(), indices.end(), 0u);
    userIndices = std::move(indices);
}

void Toolbar::Implementation::refreshSelectedServer()
{
    loadUserLabels();
    if (selectedUser.value() >= userLabels.size() && selectedUser.value() != 0u)
        selectedUser = 0u;
    reloadLayouts();
}

std::optional<Persistence::TerminalEngineType> Toolbar::Implementation::selectedServerType() const
{
    auto const& sessions = stateHolder->stateCache().sessions;
    const auto iter = sessions.find(activeTerminalEngine.value());
    if (iter == sessions.end())
        return std::nullopt;
    return iter->second.type;
}

std::string Toolbar::Implementation::layoutLabel(std::string const& name) const
{
    if (name == Constants::defaultLayoutName)
        return language->get("toolbar", "defaultLayout");
    return name;
}

void Toolbar::Implementation::showSaveError(std::string const& error)
{
    confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("toolbar", "errorSavingSettingsHeader"),
        .text = fmt::format(
            fmt::runtime(language->get("toolbar", "errorSavingSettings") + ": {}"), language->translate(error)
        ),
        .buttons = ConfirmDialog::Button::Ok,
    });
}

Nui::ElementRenderer Toolbar::Implementation::userSelect()
{
    using namespace Nui::Attributes;
    using Nui::Elements::span;
    namespace Snc = ScriptNuiComponents;

    // clang-format off
    return Snc::select(Snc::SelectOptions<decltype(selectedUser), decltype(userIndices)>{
        .activeOption = selectedUser,
        .options = userIndices,
        .attributes = {
            title = language->get("toolbar", "userSelect"),
            style = Nui::observe(userIndices).generate([](std::vector<std::size_t> const& indices) -> std::string {
                return indices.size() < 2u ? "display: none;" : "";
            }),
        },
        .label = language->get("toolbar", "userLabel"),
        .activeRenderer = [this](auto const&) -> Nui::ElementRenderer {
            return span{}(Nui::observe(selectedUser, userIndices), [this]() -> std::string {
                if (selectedUser.value() >= userLabels.size())
                    return "";
                return userLabels[selectedUser.value()];
            });
        },
        .elementRenderer = [this](std::size_t index) -> Nui::ElementRenderer {
            if (index >= userLabels.size())
                return Nui::nil();
            return span{}(userLabels[index]);
        },
        .makeId = []() {
            return Nui::val::global("generateId")().as<std::string>();
        },
    });
    // clang-format on
}

void Toolbar::Implementation::reloadLayouts()
{
    std::vector<std::string> names{std::string{Constants::defaultLayoutName}};
    auto const& sessionLayouts = stateHolder->stateCache().sessionLayouts;
    if (const auto type = selectedServerType(); type && sessionLayouts)
    {
        for (auto const& [name, layout] : sessionLayouts->of(*type))
            names.push_back(name);
    }
    if (!std::ranges::contains(names, selectedLayout.value()))
        selectedLayout = std::string{Constants::defaultLayoutName};
    if (layouts.value() != names)
        layouts = std::move(names);
}

void Toolbar::saveLayout()
{
    LocalSession* session = impl_->sessionArea ? impl_->sessionArea->getActiveSession() : nullptr;
    auto layout = session ? session->getLayout() : std::nullopt;
    if (!layout)
    {
        impl_->confirmDialog->open({
            .headerText = language->get("settings", "layoutSetting", "saveLayoutErrorHeader"),
            .text = language->get("settings", "layoutSetting", "saveLayoutErrorText"),
            .buttons = ConfirmDialog::Button::Ok,
        });
        return;
    }

    const auto type = session->engineOptions().type;
    const auto& selected = impl_->selectedLayout.value();
    impl_->inputDialog->open({
        .whatFor = saveLayoutPromptOf(type),
        .headerText = language->get("settings", "layoutSetting", "addLayoutKeyHeader"),
        .initialValue = selected == Constants::defaultLayoutName ? std::string{} : selected,
        .onConfirm =
            [this, type, layout = std::move(*layout)](std::optional<std::string> const& layoutName)
        {
            if (!layoutName || layoutName->empty())
                return;

            if (*layoutName == Constants::defaultLayoutName)
            {
                impl_->confirmDialog->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("settings", "layoutSetting", "saveLayoutErrorHeader"),
                    .text = language->get("toolbar", "layoutNameReserved"),
                    .buttons = ConfirmDialog::Button::Ok,
                });
                return;
            }

            auto const& sessionLayouts = impl_->stateHolder->stateCache().sessionLayouts;
            if (!sessionLayouts || !sessionLayouts->of(type).contains(*layoutName))
            {
                storeLayout(type, *layoutName, layout);
                return;
            }

            impl_->confirmDialog->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
                .headerText = language->get("toolbar", "overwriteLayoutHeader"),
                .text = fmt::format(fmt::runtime(language->get("toolbar", "overwriteLayout") + ": {}"), *layoutName),
                .buttons = ConfirmDialog::Button::Ok | ConfirmDialog::Button::Cancel,
                .onClose =
                    [this, type, layoutName = *layoutName, layout](std::optional<ConfirmDialog::Button> button)
                {
                    if (button == ConfirmDialog::Button::Ok)
                        storeLayout(type, layoutName, layout);
                },
            });
        },
    });
}

void Toolbar::storeLayout(
    Persistence::TerminalEngineType type,
    std::string const& layoutName,
    nlohmann::json const& layout
)
{
    modifyLayouts(
        type,
        [layoutName, layout](std::map<std::string, nlohmann::json>& layouts)
        {
            layouts[layoutName] = layout;
        },
        layoutName
    );
}

void Toolbar::deleteLayout()
{
    const auto type = impl_->selectedServerType();
    const auto layoutName = impl_->selectedLayout.value();
    if (!type || layoutName == Constants::defaultLayoutName)
        return;

    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Warning,
        .headerText = language->get("settings", "layoutSetting", "removeLayoutKeyConfirmHeader"),
        .text = fmt::format(
            fmt::runtime(language->get("settings", "layoutSetting", "removeLayoutKeyConfirmText") + ": {}"), layoutName
        ),
        .buttons = ConfirmDialog::Button::Ok | ConfirmDialog::Button::Cancel,
        .onClose =
            [this, type = *type, layoutName](std::optional<ConfirmDialog::Button> button)
        {
            if (button != ConfirmDialog::Button::Ok)
                return;
            modifyLayouts(
                type,
                [layoutName](std::map<std::string, nlohmann::json>& layouts)
                {
                    layouts.erase(layoutName);
                },
                std::string{Constants::defaultLayoutName}
            );
        },
    });
}

void Toolbar::modifyLayouts(
    Persistence::TerminalEngineType type,
    std::function<void(std::map<std::string, nlohmann::json>&)> modifier,
    std::string const& selectAfterwards
)
{
    impl_->stateHolder->loadModifySave(
        [type, modifier = std::move(modifier)](Persistence::State& state)
        {
            if (!state.sessionLayouts)
                state.sessionLayouts.emplace();
            modifier(state.sessionLayouts->of(type));
        },
        [this, type, selectAfterwards](std::optional<std::string> const& error)
        {
            if (error)
            {
                impl_->showSaveError(*error);
                return;
            }
            if (impl_->selectedServerType() != type)
                return;
            impl_->selectedLayout = selectAfterwards;
            impl_->reloadLayouts();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    );
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(Toolbar);

Nui::ElementRenderer Toolbar::Implementation::notificationsButton()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::span;
    namespace Snc = ScriptNuiComponents;

    if (!notificationCenter)
    {
        Log::error("Toolbar: notificationCenter is not set.");
        return Nui::nil();
    }

    const auto severityName = [](NotificationSeverity severity) -> std::string {
        return severity == NotificationSeverity::Error ? "error" : "warning";
    };

    // The badge is rendered anew on every change, which replays its pop animation for each arrival.
    // clang-format off
    return span{
        class_ = "toolbar-notifications",
        "data-attention"_attr = observe(notificationCenter->attention()).generate([this, severityName]() -> std::string {
            auto const& attention = notificationCenter->attention().value();
            return attention.unread == 0 ? std::string{} : severityName(attention.worst);
        }),
    }(
        Snc::button({
            .icon = Ui5Icons::bell(),
            .attributes = {
                Nui::Attributes::title = language->get("notificationLog", "title"),
                onClick = [this]() {
                    notificationCenter->open();
                },
            },
        }),
        span{class_ = "toolbar-notifications-badge-host"}(
            observe(notificationCenter->attention()),
            [this, severityName]() -> Nui::ElementRenderer {
                auto const& attention = notificationCenter->attention().value();
                if (attention.unread == 0)
                    return Nui::nil();
                return span{
                    class_ = "toolbar-notifications-badge",
                    "data-severity"_attr = severityName(attention.worst),
                }(attention.unread > 99 ? std::string{"99+"} : std::to_string(attention.unread));
            }
        )
    );
    // clang-format on
}

Nui::ElementRenderer Toolbar::operator()()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div; // because of the global div.
    namespace Snc = ScriptNuiComponents;

    // clang-format off
    return div{TEST_ID("toolbar") TEST_ATTRIBUTE("server-loads", impl_->serverLoads) class_ = "toolbar"}(
        div{class_ = "toolbar-brand-mark"}(
            Frontend::brandMarkSvg()
        ),
        Snc::select(Snc::SelectOptions<decltype(impl_->activeTerminalEngine), decltype(impl_->terminalEngines)>{
            .activeOption = impl_->activeTerminalEngine,
            .options = impl_->terminalEngines,
            .attributes = {
                TEST_ID("server-select")
                TEST_ATTRIBUTE("selected", impl_->activeTerminalEngine)
            },
            .label = language->get("toolbar", "serverLabel"),
            .makeId = [](){
                return Nui::val::global("generateId")().as<std::string>();
            }
        }),
        impl_->userSelect(),
        Snc::button({
            .text = language->get("toolbar", "connect"),
            .icon = Ui5Icons::begin(),
            .attributes = {
                TEST_ID("connect")
                disabled = Nui::observe(impl_->terminalEngines).generate(
                    [](auto const& engines) -> std::optional<bool> {
                        return engines.empty() ? std::optional<bool>{true} : std::nullopt;
                    }
                ),
                onClick = [this]() {
                    if (impl_->terminalEngines.value().empty())
                        return;
                    impl_->events->onNewSession = NewSessionRequest{
                        .name = impl_->activeTerminalEngine.value(),
                        .userIndex = impl_->selectedUser.value(),
                    };
                    impl_->events->onNewSession.modifyNow();
                },
            },
            .styleVariant = Nui::observe(impl_->terminalEngines).generate(
                [](auto const& engines) {
                    return engines.empty() ? Snc::StyleVariant::Regular : Snc::StyleVariant::Primary;
                }
            ),
        }),
        Snc::button({
            .text = language->get("toolbar", "endSession"),
            .icon = GeneratedSvgs::decline(),
            .attributes = {
                TEST_ID("end-session")
                disabled = Nui::observe(impl_->sessionArea->hasActiveSession()).generate(
                    [](bool hasSession) -> std::optional<bool> {
                        return hasSession ? std::nullopt : std::optional<bool>{true};
                    }
                ),
                onClick = [this]() {
                    if (impl_->sessionArea) {
                        impl_->sessionArea->removeActiveSession();
                    } else {
                        Log::error("Toolbar::EndSession: sessionArea is not set.");
                    }
                },
            },
        }),
        div{class_ = "toolbar-separator"}(),
        Snc::button({
            .text = language->get("toolbar", "newSession"),
            .icon = GeneratedSvgs::add(),
            .attributes = {
                onClick = [this]() {
                    if (!impl_->settings) {
                        Log::error("Toolbar::AddServer: settings is not set.");
                        return;
                    }
                    impl_->settings->addNewSession();
                },
            },
            .styleVariant = Nui::observe(impl_->terminalEngines).generate(
                [](auto const& engines) {
                    return engines.empty() ? Snc::StyleVariant::Primary : Snc::StyleVariant::Transparent;
                }
            ),
        }),
        Snc::button({
            .text = language->get("toolbar", "directConnect"),
            .icon = Ui5Icons::connected(),
            .attributes = {
                onClick = [this]() {
                    if (!impl_->directConnectDialog) {
                        Log::error("Toolbar::DirectConnect: directConnectDialog is not set.");
                        return;
                    }
                    impl_->directConnectDialog->open({
                        .onConfirm = [this](DirectConnectDialog::ConfirmResult const& result) {
                            if (!impl_->sessionArea) {
                                Log::error("Toolbar::DirectConnect: sessionArea is not set.");
                                return;
                            }
                            impl_->sessionArea->addDirectConnectSession(result.sshOptions, result.inheritables);
                        },
                    });
                },
            },
            .styleVariant = Snc::StyleVariant::Transparent,
        }),
        div{class_ = "toolbar-separator"}(),
        Snc::select(Snc::SelectOptions<decltype(impl_->selectedLayout), decltype(impl_->layouts)>{
            .activeOption = impl_->selectedLayout,
            .options = impl_->layouts,
            .attributes = {
                TEST_ID("layout-select")
                TEST_ATTRIBUTE("selected", impl_->selectedLayout)
            },
            .label = language->get("toolbar", "layoutLabel"),
            .activeRenderer = [this](auto const&) -> Nui::ElementRenderer {
                return Nui::Elements::span{}(Nui::observe(impl_->selectedLayout), [this]() {
                    return impl_->layoutLabel(impl_->selectedLayout.value());
                });
            },
            .elementRenderer = [this](std::string const& name) -> Nui::ElementRenderer {
                return Nui::Elements::span{TEST_ATTRIBUTE("layout", name)}(impl_->layoutLabel(name));
            },
            .makeId = [](){
                return Nui::val::global("generateId")().as<std::string>();
            }
        }),
        Snc::button({
            .icon = Ui5Icons::save(),
            .attributes = {
                TEST_ID("save-layout")
                Nui::Attributes::title = language->get("toolbar", "saveLayout"),
                disabled = Nui::observe(impl_->sessionArea->hasActiveSession()).generate(
                    [](bool hasSession) -> std::optional<bool> {
                        return hasSession ? std::nullopt : std::optional<bool>{true};
                    }
                ),
                onClick = [this]() {
                    saveLayout();
                },
            },
        }),
        Snc::button({
            .icon = GeneratedSvgs::delete_(),
            .attributes = {
                Nui::Attributes::title = language->get("toolbar", "deleteLayout"),
                disabled = Nui::observe(impl_->selectedLayout).generate(
                    [](std::string const& layoutName) -> std::optional<bool> {
                        return layoutName == Constants::defaultLayoutName ? std::optional<bool>{true} : std::nullopt;
                    }
                ),
                onClick = [this]() {
                    deleteLayout();
                },
            },
        }),
        // spacer:
        div{
            style = "flex-grow: 1"
        }(),
        Snc::button({
            .icon = [this]() -> Nui::ElementRenderer {
                return Nui::Elements::fragment(
                    observe(impl_->events->darkLightMode),
                    [this](){
                        auto mode = impl_->events->darkLightMode.value();
                        if (mode == SharedData::DarkLightMode::System)
                            mode = impl_->themeController->getPreferredMode();

                        if (mode == SharedData::DarkLightMode::Dark)
                            return Ui5Icons::light_mode();
                        return Ui5Icons::dark_mode();
                    }
                );
            }(),
            .attributes = {
                onClick = [this]() {
                    if (impl_->events->darkLightMode.value() == SharedData::DarkLightMode::Dark) {
                        impl_->events->darkLightMode = SharedData::DarkLightMode::Light;
                    } else if (impl_->events->darkLightMode.value() == SharedData::DarkLightMode::Light) {
                        impl_->events->darkLightMode = SharedData::DarkLightMode::Dark;
                    } else {
                        const auto preferred = impl_->themeController->getPreferredMode();
                        impl_->events->darkLightMode = preferred == SharedData::DarkLightMode::Dark ? SharedData::DarkLightMode::Light : SharedData::DarkLightMode::Dark;
                    }
                    // reload theme
                    impl_->events->selectedTheme.modify();

                    impl_->stateHolder->stateCache().uiOptions.darkLightMode = impl_->events->darkLightMode.value();
                    impl_->stateHolder->loadModifySave(
                        [mode = impl_->events->darkLightMode.value()](Persistence::State& state)
                        {
                            state.uiOptions.darkLightMode = mode;
                        },
                        [this](std::optional<std::string> const& error)
                        {
                            if (error)
                                impl_->showSaveError(*error);
                        }
                    );
                },
            },
        }),
        impl_->notificationsButton(),
        Snc::button({
            .icon = Ui5Icons::signature(),
            .attributes = {
                TEST_ID("open-licenses")
                Nui::Attributes::title = language->get("licenses", "title"),
                onClick = [this]() {
                    impl_->events->licensesOpen = true;
                },
            },
        }),
        Snc::button({
            .icon = GeneratedSvgs::settings(),
            .attributes = {
                TEST_ID("open-settings")
                id = std::string{Frontend::OnboardingTargets::toolbarSettingsButtonId},
                onClick = [this]() {
                    impl_->events->settingsOpen = true;
                },
            },
        })
    );
    // clang-format on
}

std::string Toolbar::selectedLayout() const
{
    return impl_->selectedLayout.value();
}

void Toolbar::sessionArea(SessionArea& sessionArea)
{
    impl_->sessionArea = &sessionArea;
}

void Toolbar::settings(Settings& settings)
{
    impl_->settings = &settings;
}

void Toolbar::notificationCenter(NotificationCenter& center)
{
    impl_->notificationCenter = &center;
}