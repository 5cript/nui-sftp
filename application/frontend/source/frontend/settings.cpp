#include <frontend/settings.hpp>
#include <frontend/test_injections.hpp>

#include <frontend/components/icon_panel.hpp>
#include <frontend/icon_from_name.hpp>
#include <frontend/dialog/new_session_dialog.hpp>
#include <frontend/classes.hpp>
#include <frontend/state_holder_with_dialog.hpp>
#include <frontend/settings/termios_settings.hpp>
#include <frontend/settings/queue_options.hpp>
#include <frontend/settings/history_options.hpp>
#include <frontend/settings/general_settings.hpp>
#include <frontend/settings/session_options.hpp>
#include <frontend/settings/ssh_options.hpp>
#include <frontend/settings/sftp_options.hpp>
#include <frontend/settings/ftp_options.hpp>
#include <frontend/settings/proxy_options.hpp>
#include <frontend/settings/terminal_options.hpp>
#include <frontend/settings/log_options.hpp>
#include <frontend/settings/atomic_setting/combo_setting.hpp>
#include <frontend/settings/atomic_setting/text_setting.hpp>
#include <frontend/settings/atomic_setting/bool_setting.hpp>
#include <frontend/settings/atomic_setting/map_setting.hpp>
#include <frontend/settings/atomic_setting/number_setting.hpp>
#include <frontend/settings/atomic_setting/color_setting.hpp>
#include <frontend/settings/optional_converters.hpp>
#include <frontend/settings/nullopt_reset.hpp>
#include <frontend/settings/subgroup.hpp>
#include <frontend/settings/setting_group.hpp>
#include <frontend/settings/update_settings_page.hpp>
#include <frontend/settings/search/setting_factory.hpp>
#include <frontend/settings/search/settings_search.hpp>
#include <frontend/settings/search/settings_search_index.hpp>
#include <frontend/onboarding/onboarding.hpp>
#include <utility/language.hpp>
#include <log/log.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/switch.hpp>
#include <script-nui-components/select.hpp>
#include <script-nui-components/message_strip.hpp>

#include <frontend/svgs/decline.hpp>
#include <frontend/svgs/settings.hpp>
#include <frontend/svgs/it-system.hpp>
#include <frontend/svgs/delete.hpp>
#include <frontend/svgs/add.hpp>
#include <frontend/svgs/wrench.hpp>
#include <frontend/svgs/navigation-right-arrow.hpp>
#include <frontend/svgs/navigation-down-arrow.hpp>
#include <frontend/svgs/action-settings.hpp>

#include <nui/frontend/api/throttle.hpp>
#include <nui/frontend/val.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/utility/with_event_context.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/event_system/update_by_key.hpp>

#include <algorithm>
#include <iterator>

using namespace std::string_literals;
namespace Snc = ScriptNuiComponents;

namespace
{
    /**
     * @brief Reports settings the search would find but could not show, and ids that do not resolve to exactly one
     * element, so a result can never point nowhere or somewhere ambiguous.
     */
    void logSearchIndexProblems(SettingsSearchIndex const& index)
    {
        auto problems = index.verify();
        const auto document = Nui::val::global("document");
        for (auto const* entry : index.entries())
        {
            for (auto const& [scope, registration] : entry->scopes)
            {
                const auto count = document
                                       .call<Nui::val>(
                                           "querySelectorAll", fmt::format("[id=\"{}\"]", registration.htmlId)
                                       )["length"]
                                       .as<int>();
                if (count != 1)
                    problems.push_back(fmt::format("html id '{}' matches {} elements", registration.htmlId, count));
            }
        }
        for (auto const& problem : problems)
            Log::error("Settings search: {}", problem);
        Log::info("Settings search: {} settings indexed, {} problems.", index.entries().size(), problems.size());
    }

    /**
     * @brief The options of a session created in the new session dialog, with the server entered there.
     */
    Persistence::SessionOptions newSessionOptions(NewSessionDialog::ConfirmResult const& result)
    {
        auto session = Persistence::SessionOptions::create(result.iconName, result.sessionType);
        if (auto* ftp = std::get_if<Persistence::FtpSessionOptions>(&session.engine))
        {
            ftp->host = result.ftpServer.host;
            ftp->port = result.ftpServer.port;
            ftp->tlsMode = result.ftpServer.tlsMode;
            if (!result.ftpServer.userName.empty())
                ftp->users.push_back(Persistence::FtpUser{.name = result.ftpServer.userName});
        }
        return session;
    }
}

struct Settings::Implementation
{
    /**
     * @brief A session in the list on the left.
     */
    struct SessionRow
    {
        std::string sessionId{};
        std::string iconName{};

        bool operator==(SessionRow const&) const = default;
    };

    /**
     * @brief Updates of the rest of the page do not touch the settings page, see @ref updateSettingsPage.
     */
    Nui::EventContext context{};

    struct CollapsibleStates
    {
        Nui::EventContext& eventContext;
        Nui::Observed<bool> sshOptions{eventContext, true};
        Nui::Observed<bool> sftpOptions{eventContext, true};
        Nui::Observed<bool> ftpOptions{eventContext, true};
        Nui::Observed<bool> proxyOptions{eventContext, true};
        Nui::Observed<bool> termios{eventContext, true};
        Nui::Observed<bool> terminalOptions{eventContext, true};
        Nui::Observed<bool> queueOptions{eventContext, true};
        Nui::Observed<bool> historyOptions{eventContext, true};

        struct SessionCollapsibles
        {
            Nui::EventContext& eventContext;
            Nui::Observed<bool> overarchingSettings{eventContext, false};
            Nui::Observed<bool> sshOptions{eventContext, true};
            Nui::Observed<bool> sftpOptions{eventContext, true};
            Nui::Observed<bool> ftpOptions{eventContext, true};
            Nui::Observed<bool> proxyOptions{eventContext, true};
            Nui::Observed<bool> terminalOptions{eventContext, true};
            Nui::Observed<bool> termios{eventContext, true};
            Nui::Observed<bool> queueOptions{eventContext, true};
            Nui::Observed<bool> historyOptions{eventContext, true};
        } sessionCollapsibles{eventContext};
    } collapsibleStates{context};

    Persistence::StateHolder* stateHolder;
    FrontendEvents* events;
    InputDialog* inputDialog;
    ConfirmDialog* confirmDialog;
    MultiInputDialog* multiInputDialog;
    NewSessionDialog* newSessionDialog{nullptr};
    Nui::ThrottledFunction throttledSave{};
    Nui::ThrottledFunction throttledReloadInheritance{};
    Nui::Observed<Settings::Section> activeSection{context, Settings::Section::GeneralSettings};
    Nui::Observed<std::optional<std::string>> activeSession{context};
    /**
     * @brief The session whose values the session editor holds. None until those of the active session are loaded.
     */
    std::optional<std::string> loadedSession{};
    Nui::Observed<bool> saveInProgress{context, false};
    bool applyingToUi{false};

    Nui::Observed<std::vector<SessionRow>> sessionRows{context};

    auto findSessionRow(std::string const& sessionId) const
    {
        return std::ranges::find(sessionRows.value(), sessionId, &SessionRow::sessionId);
    }

    /**
     * @brief Every setting below registers itself here, so it is declared first and outlives them.
     */
    SettingsSearchIndex searchIndex{};

    GeneralSettings generalSettings;
    TermiosSettings termiosSettings;
    SshOptions sshOptions;
    SftpOptions sftpOptions;
    FtpOptions ftpOptions;
    ProxyOptions proxyOptions;
    TerminalOptions terminalOptions;
    QueueOptions queueOptions;
    HistoryOptions historyOptions;

    // Values exchange here when switching, we dont have X session option uis, also because performance wise
    // impractical.
    SessionOptions currentSessionOptions;

    std::unique_ptr<SettingsSearch> search{};

    Nui::Observed<bool> wasInitiallyLoaded{context, false};
    Nui::Observed<bool> initialLoadDone{context, false};
    /** @brief The session whose values the page shows, empty while they load. */
    TEST_ONLY(Nui::Observed<std::string> shownSession{context};)

    // Tracks whether the user has modified any setting that only takes effect
    // after an app restart. The baseline is captured each time the settings
    // dialog opens; listeners on the critical fields flip requiresRestart
    // whenever the current value diverges from the baseline (and back to
    // false if the user reverts).
    struct RestartCriticalBaseline
    {
        std::string languageCode;
        std::string logDirectory;
        bool disableFileLogging{false};
        std::optional<std::filesystem::path> temporaryDownloadsDirectory;
        std::optional<int> concurrency;
        std::optional<int> bulkConcurrency;
        std::optional<int> ftpEngineThreads;
    };
    Nui::Observed<bool> requiresRestart{context, false};
    RestartCriticalBaseline restartBaseline{};

    Nui::ListenRemover<decltype(FrontendEvents::settingsOpen)> settingsOpenListener{};
    Nui::ListenRemover<decltype(FrontendEvents::requestedSettingScrollId)> requestedSettingScrollIdListener{};

    void captureRestartBaseline()
    {
        restartBaseline = RestartCriticalBaseline{
            .languageCode = generalSettings.localization.language.value(),
            .logDirectory = generalSettings.logOptions.logDirectory.value(),
            .disableFileLogging = generalSettings.logOptions.disableFileLogging.value(),
            .temporaryDownloadsDirectory = generalSettings.localFilesystemOptions.temporaryDownloadsDirectory.value(),
            .concurrency = sftpOptions.concurrency.value(),
            .bulkConcurrency = sftpOptions.bulkConcurrency.value(),
            .ftpEngineThreads = generalSettings.connections.ftpEngineThreads.value(),
        };
        requiresRestart = false;
    }

    void recomputeRequiresRestart()
    {
        if (applyingToUi)
            return;
        requiresRestart = generalSettings.localization.language.value() != restartBaseline.languageCode ||
            generalSettings.logOptions.logDirectory.value() != restartBaseline.logDirectory ||
            generalSettings.logOptions.disableFileLogging.value() != restartBaseline.disableFileLogging ||
            generalSettings.localFilesystemOptions.temporaryDownloadsDirectory.value() !=
                restartBaseline.temporaryDownloadsDirectory ||
            sftpOptions.concurrency.value() != restartBaseline.concurrency ||
            sftpOptions.bulkConcurrency.value() != restartBaseline.bulkConcurrency ||
            generalSettings.connections.ftpEngineThreads.value() != restartBaseline.ftpEngineThreads;
    }

    Implementation(
        Persistence::StateHolder* stateHolder,
        FrontendEvents* events,
        std::function<std::optional<nlohmann::json>(Persistence::TerminalEngineType)> const& obtainCurrentLayout,
        InputDialog& inputDialog,
        ConfirmDialog& confirmDialog,
        MultiInputDialog& multiInputDialog,
        NewSessionDialog& newSessionDialog,
        std::invocable auto const& onChange,
        std::invocable auto const& reloadInheritance
    )
        : stateHolder{stateHolder}
        , events{events}
        , inputDialog{&inputDialog}
        , confirmDialog{&confirmDialog}
        , multiInputDialog{&multiInputDialog}
        , newSessionDialog{&newSessionDialog}
        , generalSettings{
              SettingFactory{&searchIndex, SettingScope::General, context},
              onChange,
              events,
              obtainCurrentLayout,
              confirmDialog,
              inputDialog,
              multiInputDialog
          }
        , termiosSettings{inheritable().within({"termiosGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , sshOptions{inheritable().within({"sshOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }, inputDialog, multiInputDialog}
        , sftpOptions{inheritable().within({"sftpOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , ftpOptions{inheritable().within({"ftpOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , proxyOptions{inheritable().within({"proxyOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , terminalOptions{inheritable().within({"terminalOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , queueOptions{inheritable().within({"queueOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , historyOptions{inheritable().within({"historyOptionsGroupName"}), [onChange, reloadInheritance]()
              {
                  onChange();
                  reloadInheritance();
              }}
        , currentSessionOptions{
              SettingFactory{&searchIndex, SettingScope::Session, context},
              onChange,
              confirmDialog,
              inputDialog,
              multiInputDialog
          }
    {}

    SettingFactory inheritable()
    {
        return SettingFactory{&searchIndex, SettingScope::Inheritable, context};
    }
};

Settings::Settings(
    Persistence::StateHolder* stateHolder,
    FrontendEvents* events,
    std::function<std::optional<nlohmann::json>(Persistence::TerminalEngineType)> const& obtainCurrentLayout,
    InputDialog& inputDialog,
    ConfirmDialog& confirmDialog,
    MultiInputDialog& multiInputDialog,
    NewSessionDialog& newSessionDialog
)
    : impl_{std::make_unique<Implementation>(
          stateHolder,
          events,
          obtainCurrentLayout,
          inputDialog,
          confirmDialog,
          multiInputDialog,
          newSessionDialog,
          [this]()
          {
              if (impl_->applyingToUi)
                  return;
              if (impl_->throttledSave.valid())
                  impl_->throttledSave();
              impl_->recomputeRequiresRestart();
          },
          [this]()
          {
              if (impl_->throttledReloadInheritance.valid())
                  impl_->throttledReloadInheritance();
          }
      )}
{
    impl_->search = std::make_unique<SettingsSearch>(
        impl_->searchIndex,
        *impl_->stateHolder,
        *impl_->events,
        impl_->context,
        [this]()
        {
            return impl_->activeSection.value() == Section::Session ? impl_->activeSession.value() : std::nullopt;
        },
        [this](SettingsSearchIndex::Entry const& entry, SettingsSearch::Target const& target)
        {
            auto const* registration = entry.renderedScope(target.scope);
            if (!registration)
                return;
            const auto htmlId = registration->htmlId;
            switch (target.scope)
            {
                case SettingScope::General:
                    activateSection(Section::GeneralSettings);
                    break;
                case SettingScope::Inheritable:
                    activateSection(Section::GlobalInheritables);
                    break;
                case SettingScope::Session:
                    if (!target.sessionId)
                        return;
                    activateSession(*target.sessionId);
                    break;
            }
            impl_->events->requestOpenSettingsAtId(htmlId);
        }
    );

    Nui::throttle(
        500,
        [this]()
        {
            onChange();
        },
        [this](Nui::ThrottledFunction&& func)
        {
            impl_->throttledSave = std::move(func);
        },
        true
    );

    Nui::throttle(
        500,
        [this]()
        {
            reloadInheritance();
            updateSettingsPage(impl_->context);
        },
        [this](Nui::ThrottledFunction&& func)
        {
            impl_->throttledReloadInheritance = std::move(func);
        },
        true
    );

    impl_->settingsOpenListener = Nui::smartListen(
        impl_->events->settingsOpen,
        [this](bool open)
        {
            if (open)
            {
                applySettingsToUi();
                if (!*impl_->wasInitiallyLoaded)
                {
                    // Three-pass reveal:
                    //  Frame 1: loader-only tree paints.
                    //  Frame 2: mount heavy sections() subtree (still covered by loader).
                    //  Frame 3: hide loader — content is already laid out underneath.
                    // rAF callbacks receive a DOMHighResTimeStamp; the Nui::bind
                    // functor must accept it or emscripten raises a BindingError
                    // (void0ArgsFunctor called with 1 argument).
                    auto raf = Nui::val::global("requestAnimationFrame");
                    raf(Nui::bind(
                        [raf, this](Nui::val)
                        {
                            raf(Nui::bind(
                                [raf, this](Nui::val)
                                {
                                    impl_->wasInitiallyLoaded = true;
                                    updateSettingsPage(impl_->context);
                                    raf(Nui::bind(
                                        [this](Nui::val)
                                        {
                                            impl_->initialLoadDone = true;
                                            impl_->events->settingsInitialLoadComplete = true;
                                            updateSettingsPage(impl_->context);
                                            logSearchIndexProblems(impl_->searchIndex);
                                        },
                                        std::placeholders::_1
                                    ));
                                },
                                std::placeholders::_1
                            ));
                        },
                        std::placeholders::_1
                    ));
                }
            }
        }
    );

    // Reacts to requestOpenSettingsAtId: poll until the target element is
    // mounted (settings render is multi-frame on first open), walk up to its
    // [data-settings-section] ancestor to decide which Section to activate,
    // then scroll into view and briefly highlight.
    impl_->requestedSettingScrollIdListener = Nui::smartListen(
        impl_->events->requestedSettingScrollId,
        [this](std::optional<std::string> const& htmlId)
        {
            if (!htmlId || htmlId->empty())
                return;

            // Consume the request immediately so re-entry via nullopt doesn't
            // recurse and a follow-up request with the same id still fires.
            const std::string idCopy = *htmlId;
            impl_->events->requestedSettingScrollId = std::nullopt;

            // Polls up to ~30 frames (~500ms @ 60Hz) for the element to mount.
            // Settings rendering takes up to 3 rAF on first open; this comfortably
            // absorbs that without arbitrary sleeps.
            auto attempts = std::make_shared<int>(0);
            static constexpr int maxAttempts = 30;
            auto tryLocate = std::make_shared<std::function<void()>>();
            *tryLocate = [this, idCopy, attempts, tryLocate]()
            {
                auto document = Nui::val::global("document");
                auto element = document.call<Nui::val>("getElementById", idCopy);
                if (element.isNull() || element.isUndefined())
                {
                    if (++(*attempts) >= maxAttempts)
                    {
                        Log::warn(
                            "requestedSettingScrollId: no element with id '{}' after {} frames", idCopy, maxAttempts
                        );
                        return;
                    }
                    Nui::val::global("requestAnimationFrame")(Nui::bind(
                        [tryLocate](Nui::val)
                        {
                            (*tryLocate)();
                        },
                        std::placeholders::_1
                    ));
                    return;
                }

                auto section = element.call<Nui::val>("closest", std::string{"[data-settings-section]"});
                if (section.isNull() || section.isUndefined())
                {
                    Log::warn("requestedSettingScrollId: element '{}' has no [data-settings-section] ancestor", idCopy);
                    return;
                }

                const auto sectionName = section["dataset"]["settingsSection"].as<std::string>();
                if (sectionName == "GeneralSettings")
                    impl_->activeSection = Section::GeneralSettings;
                else if (sectionName == "GlobalInheritables")
                    impl_->activeSection = Section::GlobalInheritables;
                else if (sectionName == "Session")
                    impl_->activeSection = Section::Session;
                else
                {
                    Log::warn("requestedSettingScrollId: unknown section '{}'", sectionName);
                    return;
                }
                updateSettingsPage(impl_->context);

                // Expand any collapsed settings-group ancestors so the target
                // isn't hidden behind a max-height:0 group.
                Nui::val::global("addressableSettings").call<void>("expandCollapsedGroupsContaining", idCopy);

                // rAF twice so the section display-swap + any group expansion
                // have painted before scroll measurement.
                auto raf = Nui::val::global("requestAnimationFrame");
                raf(Nui::bind(
                    [raf, idCopy](Nui::val)
                    {
                        raf(Nui::bind(
                            [idCopy](Nui::val)
                            {
                                Nui::val::global("addressableSettings").call<void>("scrollToAndHighlight", idCopy);
                            },
                            std::placeholders::_1
                        ));
                    },
                    std::placeholders::_1
                ));
            };
            (*tryLocate)();
        }
    );
}
ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(Settings);

void Settings::applySettingsToState(Persistence::State& state, std::optional<std::string> const& copiedGroup)
{
    // Uncategorized / General:
    impl_->generalSettings.applyToState(state);

    auto synchronizeGroupKeys = [](auto& map, auto const& groupKeys)
    {
        // Remove entries not in groupKeys
        for (auto it = map.begin(); it != map.end();)
        {
            if (std::find(groupKeys.begin(), groupKeys.end(), it->first) == groupKeys.end())
                it = map.erase(it);
            else
                ++it;
        }
    };

    // Starts from the saved group: a setting with an invalid input keeps its saved value.
    auto savedGroup = [&copiedGroup](auto const& map, std::string const& groupKey)
    {
        const auto iter = map.contains(groupKey) ? map.find(groupKey) : map.find(copiedGroup.value_or(groupKey));
        return iter == map.end() ? typename std::decay_t<decltype(map)>::mapped_type{} : iter->second;
    };

    // Termios
    if (impl_->termiosSettings.groupKey.value())
    {
        auto termiosEntry = savedGroup(state.termios, *impl_->termiosSettings.groupKey.value());
        impl_->termiosSettings.applyToState(termiosEntry);
        synchronizeGroupKeys(state.termios, impl_->termiosSettings.groupKeys.value());
        state.termios[*impl_->termiosSettings.groupKey.value()] = std::move(termiosEntry);
    }

    // SSH Options:
    if (impl_->sshOptions.groupKey.value())
    {
        auto sshOptionsEntry = savedGroup(state.sshOptions, *impl_->sshOptions.groupKey.value());
        impl_->sshOptions.applyToState(sshOptionsEntry);
        synchronizeGroupKeys(state.sshOptions, impl_->sshOptions.groupKeys.value());
        state.sshOptions[*impl_->sshOptions.groupKey.value()] = std::move(sshOptionsEntry);
    }

    // SftpOptions:
    if (impl_->sftpOptions.groupKey.value())
    {
        auto sftpOptionsEntry = savedGroup(state.sftpOptions, *impl_->sftpOptions.groupKey.value());
        impl_->sftpOptions.applyToState(sftpOptionsEntry);
        synchronizeGroupKeys(state.sftpOptions, impl_->sftpOptions.groupKeys.value());
        state.sftpOptions[*impl_->sftpOptions.groupKey.value()] = std::move(sftpOptionsEntry);
    }

    // FTP Options:
    if (impl_->ftpOptions.groupKey.value())
    {
        auto ftpOptionsEntry = savedGroup(state.ftpOptions, *impl_->ftpOptions.groupKey.value());
        impl_->ftpOptions.applyToState(ftpOptionsEntry);
        synchronizeGroupKeys(state.ftpOptions, impl_->ftpOptions.groupKeys.value());
        state.ftpOptions[*impl_->ftpOptions.groupKey.value()] = std::move(ftpOptionsEntry);
    }

    // Proxy Options:
    if (impl_->proxyOptions.groupKey.value())
    {
        auto proxyOptionsEntry = savedGroup(state.proxyOptions, *impl_->proxyOptions.groupKey.value());
        impl_->proxyOptions.applyToState(proxyOptionsEntry);
        synchronizeGroupKeys(state.proxyOptions, impl_->proxyOptions.groupKeys.value());
        state.proxyOptions[*impl_->proxyOptions.groupKey.value()] = std::move(proxyOptionsEntry);
    }

    // Terminal Options
    if (impl_->terminalOptions.groupKey.value())
    {
        auto terminalOptionsEntry = savedGroup(state.terminalOptions, *impl_->terminalOptions.groupKey.value());
        impl_->terminalOptions.applyToState(terminalOptionsEntry);
        synchronizeGroupKeys(state.terminalOptions, impl_->terminalOptions.groupKeys.value());
        state.terminalOptions[*impl_->terminalOptions.groupKey.value()] = std::move(terminalOptionsEntry);
    }

    // Queue Options:
    if (impl_->queueOptions.groupKey.value())
    {
        auto queueOptionsEntry = savedGroup(state.queueOptions, *impl_->queueOptions.groupKey.value());
        impl_->queueOptions.applyToState(queueOptionsEntry);
        synchronizeGroupKeys(state.queueOptions, impl_->queueOptions.groupKeys.value());
        state.queueOptions[*impl_->queueOptions.groupKey.value()] = std::move(queueOptionsEntry);
    }

    // History Options:
    if (impl_->historyOptions.groupKey.value())
    {
        auto historyOptionsEntry = savedGroup(state.historyOptions, *impl_->historyOptions.groupKey.value());
        impl_->historyOptions.applyToState(historyOptionsEntry);
        synchronizeGroupKeys(state.historyOptions, impl_->historyOptions.groupKeys.value());
        state.historyOptions[*impl_->historyOptions.groupKey.value()] = std::move(historyOptionsEntry);
    }

    // Session Options:
    applyLoadedSessionToState();
}

void Settings::applySettingsToUi()
{
    impl_->events->onReloadThemes.modifyNow();
    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this](bool success, Persistence::State const&)
        {
            if (!success)
                return;

            impl_->applyingToUi = true;
            Nui::ScopeExit clearApplyingFlag{[this]() noexcept
                {
                    impl_->applyingToUi = false;
                }};

            std::vector<Implementation::SessionRow> sessionRows{};
            for (auto const& [sessionId, session] : impl_->stateHolder->stateCache().sessions)
                sessionRows.push_back({.sessionId = sessionId, .iconName = session.icon});
            Nui::updateByKey(impl_->sessionRows, std::move(sessionRows), &Implementation::SessionRow::sessionId);

            impl_->generalSettings.loadFromState(impl_->stateHolder->stateCache());

            const auto initialKey = [](auto const& map)
            {
                if (map.empty())
                    return "default"s;
                auto findDefault = map.find("default");
                if (findDefault != map.end())
                    return "default"s;
                return map.begin()->first;
            };
            const auto groupKeys = [](auto const& map)
            {
                std::vector<std::string> keys;
                keys.reserve(map.size());
                for (auto const& [key, _] : map)
                    keys.push_back(key);
                return keys;
            };
            impl_->termiosSettings.groupKey = initialKey(impl_->stateHolder->stateCache().termios);
            impl_->termiosSettings.groupKeys = groupKeys(impl_->stateHolder->stateCache().termios);
            loadTermiosSettingsFromStateByKey(
                impl_->termiosSettings.groupKey.value(), impl_->stateHolder->stateCache()
            );

            impl_->sshOptions.groupKey = initialKey(impl_->stateHolder->stateCache().sshOptions);
            impl_->sshOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().sshOptions);
            loadSshSettingsFromStateByKey(impl_->sshOptions.groupKey.value(), impl_->stateHolder->stateCache());

            impl_->sftpOptions.groupKey = initialKey(impl_->stateHolder->stateCache().sftpOptions);
            impl_->sftpOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().sftpOptions);
            loadSftpOptionsFromStateByKey(impl_->sftpOptions.groupKey.value(), impl_->stateHolder->stateCache());

            impl_->ftpOptions.groupKey = initialKey(impl_->stateHolder->stateCache().ftpOptions);
            impl_->ftpOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().ftpOptions);
            loadFtpOptionsFromStateByKey(impl_->ftpOptions.groupKey.value(), impl_->stateHolder->stateCache());

            impl_->proxyOptions.groupKey = initialKey(impl_->stateHolder->stateCache().proxyOptions);
            impl_->proxyOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().proxyOptions);
            loadProxyOptionsFromStateByKey(impl_->proxyOptions.groupKey.value(), impl_->stateHolder->stateCache());

            impl_->terminalOptions.groupKey = initialKey(impl_->stateHolder->stateCache().terminalOptions);
            impl_->terminalOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().terminalOptions);
            loadTerminalOptionsFromStateByKey(
                impl_->terminalOptions.groupKey.value(), impl_->stateHolder->stateCache()
            );

            impl_->queueOptions.groupKey = initialKey(impl_->stateHolder->stateCache().queueOptions);
            impl_->queueOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().queueOptions);
            loadQueueOptionsFromStateByKey(impl_->queueOptions.groupKey.value(), impl_->stateHolder->stateCache());

            impl_->historyOptions.groupKey = initialKey(impl_->stateHolder->stateCache().historyOptions);
            impl_->historyOptions.groupKeys = groupKeys(impl_->stateHolder->stateCache().historyOptions);
            loadHistoryOptionsFromStateByKey(
                impl_->historyOptions.groupKey.value(), impl_->stateHolder->stateCache()
            );

            if (*impl_->activeSection == Section::Session && *impl_->activeSession)
            {
                const auto sessionId = **impl_->activeSession;
                if (impl_->stateHolder->stateCache().sessions.contains(sessionId))
                {
                    impl_->currentSessionOptions.loadFromState(
                        impl_->stateHolder->stateCache().sessions.at(sessionId), true
                    );
                    impl_->loadedSession = sessionId;
                }
            }

            reloadInheritance();

            impl_->captureRestartBaseline();

            updateSettingsPage(impl_->context);
        }
    );
}

void Settings::loadTermiosSettingsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.termios.contains(*key))
        return;
    impl_->termiosSettings.loadFromState(state.termios.at(*key));
}
void Settings::loadSshSettingsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.sshOptions.contains(*key))
        return;
    impl_->sshOptions.loadFromState(state.sshOptions.at(*key), false);
}
void Settings::loadSftpOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.sftpOptions.contains(*key))
        return;

    impl_->sftpOptions.loadFromState(state.sftpOptions.at(*key), false);
}
void Settings::loadFtpOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.ftpOptions.contains(*key))
        return;
    impl_->ftpOptions.loadFromState(state.ftpOptions.at(*key), false);
}
void Settings::loadProxyOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.proxyOptions.contains(*key))
        return;
    impl_->proxyOptions.loadFromState(state.proxyOptions.at(*key), false);
}
void Settings::loadTerminalOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.terminalOptions.contains(*key))
        return;
    impl_->terminalOptions.loadFromState(state.terminalOptions.at(*key));
}
void Settings::loadQueueOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.queueOptions.contains(*key))
        return;
    impl_->queueOptions.loadFromState(state.queueOptions.at(*key));
}

void Settings::loadHistoryOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state)
{
    if (!key || !state.historyOptions.contains(*key))
        return;
    impl_->historyOptions.loadFromState(state.historyOptions.at(*key));
}

void Settings::reloadInheritables()
{
    if (*impl_->activeSection != Section::GlobalInheritables)
        return;

    impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKeys = *impl_->sshOptions.groupKeys;
    impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKeys = *impl_->ftpOptions.groupKeys;
    impl_->currentSessionOptions.sftpOptions.groupKeys = *impl_->sftpOptions.groupKeys;
    impl_->currentSessionOptions.proxyOptions.groupKeys = *impl_->proxyOptions.groupKeys;
    impl_->currentSessionOptions.termios.groupKeys = *impl_->termiosSettings.groupKeys;
    impl_->currentSessionOptions.terminalOptions.groupKeys = *impl_->terminalOptions.groupKeys;
    impl_->currentSessionOptions.queueOptions.groupKeys = *impl_->queueOptions.groupKeys;
    impl_->currentSessionOptions.historyOptions.groupKeys = *impl_->historyOptions.groupKeys;

    bool anyKeyChanged = false;
    if (impl_->sshOptions.groupKeys->empty())
    {
        Log::debug("SSH Options group keys empty, resetting session ssh options group key to nullopt.");
        impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->sftpOptions.groupKeys->empty())
    {
        Log::debug("SFTP Options group keys empty, resetting session sftp options group key to nullopt.");
        impl_->currentSessionOptions.sftpOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->ftpOptions.groupKeys->empty())
    {
        Log::debug("FTP Options group keys empty, resetting session ftp options group key to nullopt.");
        impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->proxyOptions.groupKeys->empty())
    {
        Log::debug("Proxy Options group keys empty, resetting session proxy options group key to nullopt.");
        impl_->currentSessionOptions.proxyOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->termiosSettings.groupKeys->empty())
    {
        Log::debug("Termios Settings group keys empty, resetting session termios group key to nullopt.");
        impl_->currentSessionOptions.termios.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->terminalOptions.groupKeys->empty())
    {
        Log::debug("Terminal Options group keys empty, resetting session terminal options group key to nullopt.");
        impl_->currentSessionOptions.terminalOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->queueOptions.groupKeys->empty())
    {
        Log::debug("Queue Options group keys empty, resetting session queue options group key to nullopt.");
        impl_->currentSessionOptions.queueOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }
    if (impl_->historyOptions.groupKeys->empty())
    {
        Log::debug("History Options group keys empty, resetting session history options group key to nullopt.");
        impl_->currentSessionOptions.historyOptions.groupKey = std::nullopt;
        anyKeyChanged = true;
    }

    loadTermiosSettingsFromStateByKey(impl_->termiosSettings.groupKey.value(), impl_->stateHolder->stateCache());
    loadSshSettingsFromStateByKey(impl_->sshOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadSftpOptionsFromStateByKey(impl_->sftpOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadFtpOptionsFromStateByKey(impl_->ftpOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadProxyOptionsFromStateByKey(impl_->proxyOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadTerminalOptionsFromStateByKey(impl_->terminalOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadQueueOptionsFromStateByKey(impl_->queueOptions.groupKey.value(), impl_->stateHolder->stateCache());
    loadHistoryOptionsFromStateByKey(impl_->historyOptions.groupKey.value(), impl_->stateHolder->stateCache());

    if (anyKeyChanged)
        impl_->throttledReloadInheritance();
}

void Settings::reloadInheritance()
{
    auto assumeDefaultsFrom = [](auto& setting, auto const& stateMap, std::optional<std::string> const& groupKey)
    {
        if (groupKey)
        {
            auto iter = stateMap.find(*groupKey);
            // The group was removed: the connects take the default group then, see State::resolveReferencesOf().
            if (iter == stateMap.end())
                iter = stateMap.find("default");
            if (iter != stateMap.end())
                return setting.assumeDefaultsFrom(iter->second);
        }
        setting.assumeDefaultsFrom({});
    };

    impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKeys = *impl_->sshOptions.groupKeys;
    impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKeys = *impl_->ftpOptions.groupKeys;
    impl_->currentSessionOptions.sftpOptions.groupKeys = *impl_->sftpOptions.groupKeys;
    impl_->currentSessionOptions.proxyOptions.groupKeys = *impl_->proxyOptions.groupKeys;
    impl_->currentSessionOptions.termios.groupKeys = *impl_->termiosSettings.groupKeys;
    impl_->currentSessionOptions.terminalOptions.groupKeys = *impl_->terminalOptions.groupKeys;
    impl_->currentSessionOptions.queueOptions.groupKeys = *impl_->queueOptions.groupKeys;
    impl_->currentSessionOptions.historyOptions.groupKeys = *impl_->historyOptions.groupKeys;

    assumeDefaultsFrom(
        impl_->currentSessionOptions.sshSessionOptions.sshOptions,
        impl_->stateHolder->stateCache().sshOptions,
        *impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.ftpSessionOptions.ftpOptions,
        impl_->stateHolder->stateCache().ftpOptions,
        *impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.sftpOptions,
        impl_->stateHolder->stateCache().sftpOptions,
        *impl_->currentSessionOptions.sftpOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.proxyOptions,
        impl_->stateHolder->stateCache().proxyOptions,
        *impl_->currentSessionOptions.proxyOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.termios,
        impl_->stateHolder->stateCache().termios,
        *impl_->currentSessionOptions.termios.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.terminalOptions,
        impl_->stateHolder->stateCache().terminalOptions,
        *impl_->currentSessionOptions.terminalOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.queueOptions,
        impl_->stateHolder->stateCache().queueOptions,
        *impl_->currentSessionOptions.queueOptions.groupKey
    );
    assumeDefaultsFrom(
        impl_->currentSessionOptions.historyOptions,
        impl_->stateHolder->stateCache().historyOptions,
        *impl_->currentSessionOptions.historyOptions.groupKey
    );
}

void Settings::save()
{
    impl_->stateHolder->save(
        [this](std::optional<std::string> const& error)
        {
            onSaveComplete(error);
        }
    );
}

void Settings::saveLoadedSession()
{
    if (!impl_->loadedSession)
        return;

    applyLoadedSessionToState();
    auto const& sessions = impl_->stateHolder->stateCache().sessions;
    const auto session = sessions.find(*impl_->loadedSession);
    if (session == sessions.end())
        return;
    impl_->stateHolder->loadModifySave(
        [sessionId = *impl_->loadedSession, edited = session->second](Persistence::State& state)
        {
            state.sessions[sessionId] = edited;
        },
        [this](std::optional<std::string> const& error)
        {
            onSaveComplete(error);
        }
    );
}

void Settings::onSaveComplete(std::optional<std::string> const& error)
{
    if (error)
    {
        impl_->confirmDialog->open({
            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
            .headerText = language->get("settings", "errorSavingSettingsHeader"),
            .text =
                fmt::format(fmt::runtime(language->get("settings", "errorSavingSettings") + ": {}"), language->translate(*error)),
            .buttons = ConfirmDialog::Button::Ok,
            .neverShowAgainId = "errorSavingSettings",
        });
    }

    impl_->saveInProgress = false;
    impl_->events->onSettingsChanged.modify();
    updateSettingsPage(impl_->context);
}

void Settings::onChange(std::optional<std::string> const& copiedGroup)
{
    impl_->saveInProgress = true;
    updateSettingsPage(impl_->context);

    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this, copiedGroup](bool success, Persistence::State const&)
        {
            if (!success)
            {
                // Saving would replace a configuration that could not be read.
                impl_->saveInProgress = false;
                updateSettingsPage(impl_->context);
                return;
            }
            applySettingsToState(impl_->stateHolder->stateCache(), copiedGroup);
            save();
        },
        language->get("settings", "errorLoadingSettings")
    );
}

Nui::ElementRenderer Settings::operator()()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    Log::info("Settings::operator()()");
    Nui::ScopeExit onLeaveOperator(
        []() noexcept
        {
            Log::info("Settings::operator()() complete");
        }
    );

    try
    {
        // clang-format off
        return Nui::withEventContext({impl_->context, Nui::globalEventContext}, div{
            TEST_ID("settings")
            TEST_ATTRIBUTE("open", impl_->events->settingsOpen)
            TEST_ATTRIBUTE("loaded", impl_->initialLoadDone)
            TEST_ATTRIBUTE("loaded-session", impl_->shownSession)
            class_ = "settings-page-background-blocker",
            style = observe(impl_->events->settingsOpen)
                .generate(
                    [](bool isOpen) -> std::string
                    {
                        return isOpen ? "display: flex;" : "display: none;";
                    }
                ),
        }(
            div{
                class_ = "settings-loader-blocker",
                style = observe(impl_->initialLoadDone).generate(
                    [](bool initialLoadDone) -> std::string
                    {
                        return initialLoadDone ? "display: none;" : "display: flex;";
                    }
                ),
            }(
                Nui::Elements::span{}(language->get("settings", "loadingSettings"))
            ),
            div{
                class_ = "settings-page",
            }(
                header(),
                div{
                    class_ = "settings-restart-banner",
                }(
                    observe(impl_->requiresRestart),
                    [](bool restartRequired) -> Nui::ElementRenderer
                    {
                        if (!restartRequired)
                            return Nui::nil();
                        return Snc::messageStrip({
                            .text = language->getObserved("settings", "restartRequiredMessage"),
                            .styleVariant = Snc::StyleVariant::Warning,
                        });
                    }
                ),
                div{
                    class_ = "settings-page-content",
                }(
                    side(),
                    div{
                        class_ = "settings-page-content main",
                    }(
                        observe(impl_->wasInitiallyLoaded),
                        [this](bool wasLoaded) {
                            if (!wasLoaded)
                                return div{}();
                            return sections();
                        }
                    )
                )
            )
        ));
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::operator(): {}", e.what());
        return div{}("Error loading settings page: "s + e.what());
    }
}

Nui::ElementRenderer Settings::sections()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    try
    {
        // clang-format off
        return div{
            class_ = "settings-page-sections"
        }(
            div{
                "data-settings-section"_attr = "GeneralSettings",
                style = observe(impl_->activeSection).generate(
                [this]() -> std::string
                {
                    return *impl_->activeSection == Section::GeneralSettings ? "" : "display: none;";
                }
            )}(impl_->generalSettings.render(
                [this](auto& currentGroupKey, auto& groupKeys) {addGroup(currentGroupKey, groupKeys);},
                [this](auto& currentGroupKey, auto& groupKeys) {removeGroup(currentGroupKey, groupKeys);},
                [this](auto& currentGroupKey, auto const& newValue, auto& groupKeys, auto inheritanceBehavior){
                    onChangeGroup(currentGroupKey, newValue, groupKeys, inheritanceBehavior);
                }
            )),
            div{
                "data-settings-section"_attr = "GlobalInheritables",
                style = observe(impl_->activeSection).generate(
                [this]() -> std::string
                {
                    return *impl_->activeSection == Section::GlobalInheritables ? "" : "display: none;";
                }
            )}(inheritableSettings()),
            div{
                "data-settings-section"_attr = "Session",
                style = observe(impl_->activeSection).generate(
                [this]() -> std::string
                {
                    return *impl_->activeSection == Section::Session ? "" : "display: none;";
                }
            )}(currentSession())
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::sections(): {}", e.what());
        return div{}("Error loading settings section: "s + e.what());
    }
}

Nui::ElementRenderer Settings::header()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        // clang-format off
        return div{
            class_ = "settings-page-header",
        }(
            iconPanel({
                .icon = GeneratedSvgs::actionsettings(),
                .color = "var(--theme-color)",
                .withBorder = true
            }),
            div{class_ = "title"}(language->getObserved("settings", "title")),
            div{
                class_ = "save-indicator",
                style = observe(impl_->saveInProgress).generate([](bool inProgress) {
                    return inProgress ? "visibility: visible;" : "visibility: hidden;";
                })
            }(
                span{}(language->getObserved("settings", "saving"))
            ),
            (*impl_->search)(),
            Snc::button({
                .icon = GeneratedSvgs::decline(),
                .attributes = {
                    TEST_ID("close-settings")
                    onClick = [this]() {
                        const bool needsRestart = impl_->requiresRestart.value();
                        impl_->events->settingsOpen = false;
                        if (!needsRestart)
                            return;
                        impl_->confirmDialog->open({
                            .styleVariant = Snc::StyleVariant::Danger,
                            .headerText = language->get("settings", "settingsRestartRequiredHeader"),
                            .text = language->get("settings", "settingsRestartRequiredText"),
                            .buttons = ConfirmDialog::Button::Ok,
                            .neverShowAgainId = "settingsRestartRequiredWarning",
                        });
                    }
                },
                .styleVariant = Snc::StyleVariant::Transparent,
            })
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::header(): {}", e.what());
        return div{}("Error loading settings header: "s + e.what());
    }
}

bool Settings::isActive(SectionSelectorOptions const& options)
{
    if (options.thisSection == Section::Session)
        return options.sessionId && *impl_->activeSession == options.sessionId.value_or("");
    else
    {
        return options.thisSection == *impl_->activeSection;
    }
}

void Settings::addNewSession()
{
    impl_->events->onAddNewSessionRequested.modify();
    impl_->newSessionDialog->open({
        .onConfirm = [this](auto const& result)
        {
            Log::info("New session created: {}.", result.sessionName);
            const auto session = newSessionOptions(result);
            const auto engineType = session.type;
            impl_->stateHolder->stateCache().sessions[result.sessionName] = session;

            impl_->stateHolder->loadModifySave(
                [sessionName = result.sessionName, session](Persistence::State& state)
                {
                    state.sessions[sessionName] = session;
                },
                [this, result, engineType](std::optional<std::string> const& error)
                {
                    if (error)
                    {
                        impl_->confirmDialog->open({
                            .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                            .headerText = language->get("settings", "errorSavingSettingsHeader"),
                            .text = fmt::format(
                                fmt::runtime(language->get("settings", "errorSavingSettings") + ": {}"), language->translate(*error)
                            ),
                            .buttons = ConfirmDialog::Button::Ok,
                            .neverShowAgainId = "errorSavingSettings",
                        });
                    }

                    impl_->sessionRows.push_back({.sessionId = result.sessionName, .iconName = result.iconName});
                    impl_->events->onSettingsChanged.modify();
                    updateSettingsPage(impl_->context);

                    // Activate the freshly-created session in the editor so
                    // the user lands directly in its config rather than
                    // having to click it in the side panel.
                    impl_->activeSection = Section::Session;
                    impl_->activeSession = result.sessionName;
                    loadSessionFromState(result.sessionName);

                    // For SSH sessions, draw the eye to the Host/IP field —
                    // that's the first thing the user must fill in to make
                    // the new session functional.
                    if (engineType == Persistence::TerminalEngineType::ssh)
                        impl_->events->requestOpenSettingsAtId("setting-session-sessionOptions-host");
                }
            );
        },
    });
}

void Settings::activateSection(Section section)
{
    saveLoadedSession();
    impl_->activeSection = section;
    impl_->activeSession = std::nullopt;
    impl_->loadedSession = std::nullopt;
}

void Settings::activateSession(std::string const& sessionId)
{
    saveLoadedSession();
    impl_->activeSection = Section::Session;
    impl_->activeSession = sessionId;
    TEST_ONLY(impl_->shownSession = std::string{};)
    loadSessionFromState(sessionId);
}

void Settings::loadSessionFromState(std::string const& sessionId)
{
    impl_->loadedSession = std::nullopt;
    loadState(
        *impl_->stateHolder,
        impl_->confirmDialog,
        [this, sessionId](bool success, Persistence::State const&)
        {
            if (!success || *impl_->activeSession != sessionId)
                return;

            Nui::WebApi::Console::log("Loading session from state: {}", sessionId);

            auto sessionIter = impl_->stateHolder->stateCache().sessions.find(sessionId);
            if (sessionIter == impl_->stateHolder->stateCache().sessions.end())
                return;
            impl_->currentSessionOptions.loadFromState(sessionIter->second, true);
            impl_->loadedSession = sessionId;
            reloadInheritance();
            TEST_ONLY(impl_->shownSession = sessionId;)
            updateSettingsPage(impl_->context);
        }
    );
}

void Settings::applyLoadedSessionToState()
{
    if (!impl_->loadedSession)
        return;

    auto sessionIter = impl_->stateHolder->stateCache().sessions.find(*impl_->loadedSession);
    if (sessionIter == impl_->stateHolder->stateCache().sessions.end())
    {
        Log::error("Tried to apply session settings to state for unknown session id: {}.", *impl_->loadedSession);
        return;
    }

    impl_->currentSessionOptions.applyToState(sessionIter->second);
}

Nui::ElementRenderer Settings::sectionSelector(SectionSelectorOptions const& options)
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        // clang-format off
        return div{
            TEST_ID("settings-section")
            TEST_ATTRIBUTE("session", options.sessionId)
            class_ = observe(impl_->activeSection, impl_->activeSession).generate(
                [this, options]()
                {
                    return fmt::format("settings-page-section-selector {}", isActive(options) ? "active" : "");
                }
            ),
            // The onboarding overlay targets the "Add New" selector by id;
            // other sections don't carry an id (kept off the wider DOM).
            id = options.thisSection == Section::Add
                ? std::string{Frontend::OnboardingTargets::settingsAddNewButtonId}
                : std::string{},
            onClick = [this, options]() {
                if (options.thisSection == Section::Add) {
                    addNewSession();
                    return;
                }

                if (options.thisSection == Section::Session && options.sessionId.has_value())
                    activateSession(*options.sessionId);
                else
                    activateSection(options.thisSection);
            },
        }(
            observe(impl_->activeSection, impl_->activeSession),
            [this, options](){
                const auto active = isActive(options);

                return fragment(
                    [icon = options.icon, active]() -> Nui::ElementRenderer {
                        return iconPanel({
                            .icon = icon,
                            .color = active ? "var(--theme-color)" : "var(--background-color)",
                            .withBorder = true
                        });
                    }(),
                    span{}(
                        observe(impl_->events->onLanguageChanged).generate(
                            [&options]() -> std::string {
                            if (options.sessionId.has_value())
                                return options.sessionId.value();

                            switch (options.thisSection) {
                                case Settings::Section::GeneralSettings:
                                    return language->get("settings", "generalSettings");
                                case Settings::Section::GlobalInheritables:
                                    return language->get("settings", "globalInheritables");
                                case Settings::Section::Session:
                                    return language->get("settings", "unknownSession");
                                case Settings::Section::Add:
                                    return language->get("settings", "addNew");
                            }
                        })
                    )
                );
            }
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::sectionSelector(): {}", e.what());
        return div{}("Error loading section selector: "s + e.what());
    }
}

Nui::ElementRenderer Settings::side()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    // clang-format off
    return div{class_ = "side"}(
        div{class_ = "configuration-text"}(
            GeneratedSvgs::settings(),
            span{}(language->getObserved("settings", "configuration"))
        ),
        sectionSelector({
            .thisSection = Settings::Section::GeneralSettings,
            .icon = GeneratedSvgs::wrench(),
        }),
        sectionSelector({
            .thisSection = Settings::Section::GlobalInheritables,
            .icon = GeneratedSvgs::settings(),
        }),
        div{style = "width: calc(100% - 20px); border-top: 1px solid gray; margin-bottom: 20px; margin-top: 10px"}(),
        div{class_ = "configuration-text"}(
            GeneratedSvgs::itsystem(),
            span{}(language->getObserved("settings", "sessionsServers"))
        ),
        sectionSelector({
            .thisSection = Settings::Section::Add,
            .icon = GeneratedSvgs::add(),
        }),
        div{style = "display: flex; flex-direction: column;"}(
            impl_->sessionRows.map([this](long long, Implementation::SessionRow const& row) -> Nui::ElementRenderer {
                return sectionSelector({
                    .thisSection = Settings::Section::Session,
                    .sessionId = row.sessionId,
                    .icon = row.iconName.empty() ? GeneratedSvgs::itsystem() : iconFromName(row.iconName),
                });
            })
        ),
        div{class_ = "settings-version"}(
            span{}(language->getObserved("settings", "version")),
            span{class_ = "settings-version-value"}(
                observe(impl_->events->appVersion).generate([this]() {
                    return impl_->events->appVersion.value().version;
                })
            )
        )
    );
    // clang-format on
}

Nui::ElementRenderer Settings::inheritableSettings()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        // clang-format off
        return fragment(
            Snc::messageStrip({
                .text = language->getObserved("settings", "inheritableSettingsInfoMessage"),
                .styleVariant = Snc::StyleVariant::Primary,
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sshOptions,
                .content = impl_->sshOptions.render(),
                .headerTitle = language->getObserved("settings", "sshOptionsGroupName"),
                .currentGroupKey = &impl_->sshOptions.groupKey,
                .groupKeys = &impl_->sshOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.ftpOptions,
                .content = impl_->ftpOptions.render(),
                .headerTitle = language->getObserved("settings", "ftpOptionsGroupName"),
                .currentGroupKey = &impl_->ftpOptions.groupKey,
                .groupKeys = &impl_->ftpOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sftpOptions,
                .content = impl_->sftpOptions.render(),
                .headerTitle = language->getObserved("settings", "sftpOptionsGroupName"),
                .currentGroupKey = &impl_->sftpOptions.groupKey,
                .groupKeys = &impl_->sftpOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.proxyOptions,
                .content = impl_->proxyOptions.render(),
                .headerTitle = language->getObserved("settings", "proxyOptionsGroupName"),
                .currentGroupKey = &impl_->proxyOptions.groupKey,
                .groupKeys = &impl_->proxyOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.terminalOptions,
                .content = impl_->terminalOptions.render(),
                .headerTitle = language->getObserved("settings", "terminalOptionsGroupName"),
                .currentGroupKey = &impl_->terminalOptions.groupKey,
                .groupKeys = &impl_->terminalOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.queueOptions,
                .content = impl_->queueOptions.render(),
                .headerTitle = language->getObserved("settings", "queueOptionsGroupName"),
                .currentGroupKey = &impl_->queueOptions.groupKey,
                .groupKeys = &impl_->queueOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.historyOptions,
                .content = impl_->historyOptions.render(),
                .headerTitle = language->getObserved("settings", "historyOptionsGroupName"),
                .currentGroupKey = &impl_->historyOptions.groupKey,
                .groupKeys = &impl_->historyOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.termios,
                .content = impl_->termiosSettings.render(),
                .headerTitle = language->getObserved("settings", "termiosGroupName"),
                .currentGroupKey = &impl_->termiosSettings.groupKey,
                .groupKeys = &impl_->termiosSettings.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheritable
            })
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::inheritableSettings(): {}", e.what());
        return div{}("Error loading inheritable settings section: "s + e.what());
    }
}

void Settings::deleteActiveSession()
{
    if (!*impl_->activeSession)
        return;

    const auto sessionId = **impl_->activeSession;
    impl_->confirmDialog->open(
        {.styleVariant = ScriptNuiComponents::StyleVariant::Warning,
            .headerText = language->get("settings", "deleteSessionConfirmHeader"),
            .text =
                fmt::format(fmt::runtime(language->get("settings", "deleteSessionConfirmText") + ": {}"), sessionId),
            .buttons = ConfirmDialog::Button::Ok | ConfirmDialog::Button::Cancel,
            .onClose = [this, sessionId](std::optional<ConfirmDialog::Button> optButton)
            {
                if (!optButton)
                    return;

                const auto button = *optButton;

                if (button != ConfirmDialog::Button::Ok)
                    return;

                impl_->stateHolder->stateCache().sessions.erase(sessionId);
                impl_->stateHolder->loadModifySave(
                    [sessionId](Persistence::State& state)
                    {
                        state.sessions.erase(sessionId);
                    },
                    [this](std::optional<std::string> const& error)
                    {
                        onSaveComplete(error);
                    }
                );

                // delete session from session selectors:
                const auto row = impl_->findSessionRow(sessionId);
                if (row != impl_->sessionRows.value().cend())
                    impl_->sessionRows.erase(row);

                impl_->activeSession = std::nullopt;
                impl_->loadedSession = std::nullopt;
                impl_->activeSection = Section::GeneralSettings;
                updateSettingsPage(impl_->context);
            }}
    );
}

void Settings::renameActiveSession()
{
    if (!*impl_->activeSession)
        return;

    const auto oldSessionId = **impl_->activeSession;
    impl_->newSessionDialog->open({
        .onConfirm =
            [this, oldSessionId](NewSessionDialog::ConfirmResult const& result)
        {
            if (result.sessionName.empty() || result.sessionName == oldSessionId)
                return;

            const auto newSessionId = result.sessionName;

            if (impl_->stateHolder->stateCache().sessions.contains(newSessionId))
            {
                impl_->confirmDialog->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("settings", "sessionNameAlreadyExistsHeader"),
                    .text = language->get("settings", "sessionNameAlreadyExists"),
                    .buttons = ConfirmDialog::Button::Ok,
                });
                return;
            }

            applyLoadedSessionToState();

            auto& sessions = impl_->stateHolder->stateCache().sessions;
            auto nodeHandle = sessions.extract(oldSessionId);
            nodeHandle.key() = newSessionId;
            sessions.insert(std::move(nodeHandle));

            impl_->stateHolder->loadModifySave(
                [oldSessionId, newSessionId, renamed = sessions.at(newSessionId)](Persistence::State& state)
                {
                    state.sessions.erase(oldSessionId);
                    state.sessions[newSessionId] = renamed;
                },
                [this](std::optional<std::string> const& error)
                {
                    onSaveComplete(error);
                }
            );

            const auto row = impl_->findSessionRow(oldSessionId);
            if (row != impl_->sessionRows.value().cend())
                impl_->sessionRows[static_cast<std::size_t>(std::distance(impl_->sessionRows.value().cbegin(), row))] =
                    Implementation::SessionRow{.sessionId = newSessionId, .iconName = row->iconName};

            impl_->activeSession = newSessionId;
            if (impl_->loadedSession)
                impl_->loadedSession = newSessionId;
            updateSettingsPage(impl_->context);
        },
        .showIconPicker = false,
        .showSessionTypePicker = false,
        .initialName = oldSessionId,
    });
}

void Settings::copyActiveSession()
{
    if (!*impl_->activeSession)
        return;

    const auto sourceSessionId = **impl_->activeSession;
    const auto sourceIcon = impl_->stateHolder->stateCache().sessions.count(sourceSessionId)
        ? impl_->stateHolder->stateCache().sessions.at(sourceSessionId).icon
        : std::string{"laptop"};
    impl_->newSessionDialog->open({
        .onConfirm =
            [this, sourceSessionId](NewSessionDialog::ConfirmResult const& result)
        {
            if (result.sessionName.empty() || result.sessionName == sourceSessionId)
                return;

            const auto newSessionId = result.sessionName;
            if (impl_->stateHolder->stateCache().sessions.contains(newSessionId))
            {
                impl_->confirmDialog->open({
                    .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                    .headerText = language->get("settings", "sessionNameAlreadyExistsHeader"),
                    .text = language->get("settings", "sessionNameAlreadyExists"),
                    .buttons = ConfirmDialog::Button::Ok,
                });
                return;
            }

            applyLoadedSessionToState();

            auto& sessions = impl_->stateHolder->stateCache().sessions;
            sessions[newSessionId] = sessions.at(sourceSessionId);
            sessions[newSessionId].icon = result.iconName;

            impl_->stateHolder->loadModifySave(
                [sourceSessionId,
                    source = sessions.at(sourceSessionId),
                    newSessionId,
                    copy = sessions.at(newSessionId)](Persistence::State& state)
                {
                    state.sessions[sourceSessionId] = source;
                    state.sessions[newSessionId] = copy;
                },
                [this](std::optional<std::string> const& error)
                {
                    onSaveComplete(error);
                }
            );

            impl_->sessionRows.push_back({.sessionId = newSessionId, .iconName = result.iconName});
            updateSettingsPage(impl_->context);
        },
        .showIconPicker = true,
        .showSessionTypePicker = false,
        .initialName = sourceSessionId,
        .initialIcon = sourceIcon,
    });
}

Nui::ElementRenderer Settings::currentSession()
{
    using namespace Nui;
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::span;

    try
    {
        // clang-format off
        auto overarchingSettings = fragment(
            div{
                class_ = "settings-session-deleter",
                style = "display: flex; gap: 8px; padding: 0 16px;"
            }(
                Snc::button({
                    .text = language->get("settings", "renameSessionButton"),
                    .icon = GeneratedSvgs::wrench(),
                    .attributes = {
                        onClick = [this]() {
                            renameActiveSession();
                        },
                    },
                }),
                Snc::button({
                    .text = language->get("settings", "copySessionButton"),
                    .icon = GeneratedSvgs::add(),
                    .attributes = {
                        onClick = [this]() {
                            copyActiveSession();
                        },
                    },
                }),
                Snc::button({
                    .text = language->get("settings", "deleteSessionButton"),
                    .icon = GeneratedSvgs::delete_(),
                    .attributes = {
                        TEST_ID("delete-session")
                        onClick = [this]() {
                            deleteActiveSession();
                        },
                    },
                    .styleVariant = Snc::StyleVariant::Danger,
                })
            ),
            subgroup(
                {.groupTitle = language->getObserved("settings", "sessionOptions", "sessionCategory"),
                    .onChange = [this]() { onChange(); }},
                fragment(
                    impl_->currentSessionOptions.terminalEngineType(),
                    impl_->currentSessionOptions.icon(),
                    impl_->currentSessionOptions.orderBy(),
                    impl_->currentSessionOptions.isStartupSession()
                )
            ),
            engineServerSettings(
                Persistence::TerminalEngineType::ssh,
                "sshSessionServerOptions",
                impl_->currentSessionOptions.sshSessionOptions.renderServerSettings([this]() {
                    onChange();
                })
            ),
            engineServerSettings(
                Persistence::TerminalEngineType::ftp,
                "ftpSessionServerOptions",
                impl_->currentSessionOptions.ftpSessionOptions.renderServerSettings([this]() {
                    onChange();
                })
            ),
            engineServerSettings(
                Persistence::TerminalEngineType::shell,
                "localSessionOptions",
                subgroup({.onChange =
                        [this]()
                    {
                        onChange();
                    }},
                    fragment(
                        impl_->currentSessionOptions.executingSessionOptions.isPty(),
                        impl_->currentSessionOptions.executingSessionOptions.command(),
                        impl_->currentSessionOptions.executingSessionOptions.arguments(),
                        impl_->currentSessionOptions.executingSessionOptions.environment(),
                        impl_->currentSessionOptions.executingSessionOptions.exitTimeoutSeconds(),
                        impl_->currentSessionOptions.executingSessionOptions.cleanEnvironment()
                    )
                )
            )
        );

        return fragment(
            group({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.overarchingSettings,
                .content = std::move(overarchingSettings),
                .headerTitle = language->getObserved("settings", "sessionOptions", "basicSettings")
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.sshOptions,
                .content = impl_->currentSessionOptions.sshSessionOptions.sshOptions.render(),
                .headerTitle = language->getObserved("settings", "sshOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.sshSessionOptions.sshOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting,
                .engineTypeFilter = &impl_->currentSessionOptions.terminalEngineType.state(),
                .engineTypeFilterValues = {Persistence::TerminalEngineType::ssh}
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.ftpOptions,
                .content = impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.render(),
                .headerTitle = language->getObserved("settings", "ftpOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.ftpSessionOptions.ftpOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting,
                .engineTypeFilter = &impl_->currentSessionOptions.terminalEngineType.state(),
                .engineTypeFilterValues = {Persistence::TerminalEngineType::ftp}
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.sftpOptions,
                .content = impl_->currentSessionOptions.sftpOptions.render(),
                .headerTitle = language->getObserved("settings", "sftpOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.sftpOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.sftpOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting,
                .engineTypeFilter = &impl_->currentSessionOptions.terminalEngineType.state(),
                .engineTypeFilterValues = {Persistence::TerminalEngineType::ssh, Persistence::TerminalEngineType::ftp}
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.proxyOptions,
                .content = impl_->currentSessionOptions.proxyOptions.render(),
                .headerTitle = language->getObserved("settings", "proxyOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.proxyOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.proxyOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting,
                .engineTypeFilter = &impl_->currentSessionOptions.terminalEngineType.state(),
                .engineTypeFilterValues = {Persistence::TerminalEngineType::ssh, Persistence::TerminalEngineType::ftp}
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.terminalOptions,
                .content = impl_->currentSessionOptions.terminalOptions.render(),
                .headerTitle = language->getObserved("settings", "terminalOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.terminalOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.terminalOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.queueOptions,
                .content = impl_->currentSessionOptions.queueOptions.render(),
                .headerTitle = language->getObserved("settings", "queueOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.queueOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.queueOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.historyOptions,
                .content = impl_->currentSessionOptions.historyOptions.render(),
                .headerTitle = language->getObserved("settings", "historyOptionsGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.historyOptions.groupKey,
                .groupKeys = &impl_->currentSessionOptions.historyOptions.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting
            }),
            optionsGroup({
                .isCollapsed = impl_->collapsibleStates.sessionCollapsibles.termios,
                .content = impl_->currentSessionOptions.termios.render(),
                .headerTitle = language->getObserved("settings", "termiosGroupName"),
                .currentGroupKey = &impl_->currentSessionOptions.termios.groupKey,
                .groupKeys = &impl_->currentSessionOptions.termios.groupKeys,
                .inheritanceBehavior = SettingGroupParameters::InheritanceBehavior::Inheriting
            })
        );
        // clang-format on
    }
    catch (std::exception const& e)
    {
        Log::error("Exception in Settings::currentSession(): {}", e.what());
        return div{}("Error loading current session settings section: "s + e.what());
    }
}

void Settings::addGroup(
    Nui::Observed<std::optional<std::string>>& currentGroupKey,
    Nui::Observed<std::vector<std::string>>& groupKeys
)
{
    impl_->inputDialog->open({
        .whatFor = language->get("settings", "groupKey"),
        .prompt = language->get("settings", "enterGroupKeyPlaceholder"),
        .headerText = language->get("settings", "groupKey"),
        .isPassword = false,
        .onConfirm = [this, &currentGroupKey, &groupKeys](std::optional<std::string> const& result)
        {
            if (result && !result->empty())
            {
                if (std::find(groupKeys->begin(), groupKeys->end(), *result) == groupKeys->end())
                {
                    const auto copiedGroup = *currentGroupKey;
                    currentGroupKey = *result;
                    groupKeys->push_back(*result);
                    groupKeys.modify();
                    reloadInheritance();
                    onChange(copiedGroup);
                    updateSettingsPage(impl_->context);
                }
                else
                {
                    // Key already exists, do nothing or show a message if needed
                    impl_->confirmDialog->open({
                        .styleVariant = Snc::StyleVariant::Warning,
                        .headerText = language->get("settings", "groupKeyExistsHeader"),
                        .text = language->get("settings", "groupKeyExistsText"),
                        .buttons = ConfirmDialog::Button::Ok,
                    });
                }
            }
        },
    });
}
void Settings::removeGroup(
    Nui::Observed<std::optional<std::string>>& currentGroupKey,
    Nui::Observed<std::vector<std::string>>& groupKeys
)
{
    const auto key = currentGroupKey->value_or(""s);
    if (key.empty())
        return;

    if (key == "default")
    {
        impl_->confirmDialog->open({
            .styleVariant = Snc::StyleVariant::Warning,
            .headerText = language->get("settings", "cannotDeleteDefaultGroupKeyHeader"),
            .text = language->get("settings", "cannotDeleteDefaultGroupKeyText"),
            .buttons = ConfirmDialog::Button::Ok,
            .neverShowAgainId = "cannotDeleteDefaultGroupKeyWarning",
        });
        return;
    }

    impl_->confirmDialog->open({
        .styleVariant = Snc::StyleVariant::Warning,
        .headerText = language->get("settings", "confirmDeleteGroupKeyHeader"),
        .text = language->get("settings", "confirmDeleteGroupKeyText"),
        .buttons = ConfirmDialog::Button::Ok | ConfirmDialog::Button::Cancel,
        .onClose = [this, &currentGroupKey, &groupKeys](std::optional<ConfirmDialog::Button> optButton)
        {
            if (!optButton)
                return;

            const auto btn = *optButton;

            if (!*currentGroupKey)
                return;

            const auto key = **currentGroupKey;

            if (btn == ConfirmDialog::Button::Ok)
            {
                groupKeys->erase(std::remove(groupKeys->begin(), groupKeys->end(), key), groupKeys->end());
                groupKeys.modify();
                if (!groupKeys->empty())
                {
                    currentGroupKey = groupKeys->front();
                }
                else
                {
                    currentGroupKey = "default"s;
                    groupKeys->push_back("default"s);
                    groupKeys.modify();
                }
                // The save writes what the editor holds, which is still the removed group.
                reloadInheritables();
                reloadInheritance();
                onChange();
                updateSettingsPage(impl_->context);
            }
        },
    });
}

void Settings::onChangeGroup(
    Nui::Observed<std::optional<std::string>>& currentGroupKey,
    std::optional<std::string> const& newValue,
    Nui::Observed<std::vector<std::string>>&,
    SettingGroupParameters::InheritanceBehavior inheritanceBehavior
)
{
    const auto key = newValue.value_or(""s);
    Log::debug("Group key changed event: {}", key);
    if (key == "</>")
        currentGroupKey = std::nullopt;
    else
        currentGroupKey = key;
    if (inheritanceBehavior == SettingGroupParameters::InheritanceBehavior::Inheritable)
        reloadInheritables();
    else if (inheritanceBehavior == SettingGroupParameters::InheritanceBehavior::Inheriting)
    {
        saveLoadedSession();
        reloadInheritance();
    }
}

Nui::ElementRenderer Settings::optionsGroup(SettingGroupParameters&& params)
{
    params.addGroup = [this](auto& currentGroupKey, auto& groupKeys)
    {
        addGroup(currentGroupKey, groupKeys);
    };
    params.removeGroup = [this](auto& currentGroupKey, auto& groupKeys)
    {
        removeGroup(currentGroupKey, groupKeys);
    };
    params.onChangeGroup =
        [this](auto& currentGroupKey, auto const& newValue, auto& groupKeys, auto inheritanceBehavior)
    {
        onChangeGroup(currentGroupKey, newValue, groupKeys, inheritanceBehavior);
    };
    return group(std::move(params));
}

Nui::ElementRenderer Settings::engineServerSettings(
    Persistence::TerminalEngineType engineType,
    std::string const& titleKey,
    Nui::ElementRenderer content
)
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;
    using Nui::Elements::h1;

    // clang-format off
    return div{
        class_ = "settings-visibility-box",
        style = Nui::observe(impl_->currentSessionOptions.terminalEngineType.state()).generate(
            [engineType](Persistence::TerminalEngineType type) {
                return type == engineType ? "" : "display: none;";
            }
        ),
    }(
        h1{
            class_ = "settings-header"
        }(language->getObserved("settings", "sessionOptions", titleKey.c_str())),
        std::move(content)
    );
    // clang-format on
}