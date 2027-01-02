#pragma once

#include <persistence/state_holder.hpp>
#include <frontend/events/frontend_events.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/dialog/multi_input_dialog.hpp>
#include <frontend/dialog/new_session_dialog.hpp>
#include <frontend/settings/termios_settings.hpp>
#include <frontend/settings/session_options.hpp>
#include <frontend/settings/setting_group.hpp>
#include <utility/language.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <roar/detail/pimpl_special_functions.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <optional>

class Settings
{
  public:
    Settings(
        Persistence::StateHolder* stateHolder,
        FrontendEvents* events,
        std::function<std::optional<nlohmann::json>(Persistence::TerminalEngineType)> const& obtainCurrentLayout,
        InputDialog& inputDialog,
        ConfirmDialog& confirmDialog,
        MultiInputDialog& multiInputDialog,
        NewSessionDialog& newSessionDialog
    );
    ROAR_PIMPL_SPECIAL_FUNCTIONS(Settings);

    Nui::ElementRenderer operator()();

    /**
     * @brief Renders the sections once the page was painted and has nothing else to do, so that the first opening does
     * not wait for them. Call it when the rest of the page is there.
     */
    void prepareWhenIdle();

    void applySettingsToUi();

    /** @brief Open the new-session dialog; on confirm, create the session, persist it,
     *         activate it in Settings and scroll to its Host field. Safe to call when
     *         the Settings panel is closed -- it will open via requestOpenSettingsAtId.
     */
    void addNewSession();

  private:
    /**
     * @brief Puts the sections on the page, if they are not there yet.
     */
    void showSections();

    /**
     * @brief Shows the values of the configuration as it was loaded last.
     */
    void applyStateCacheToUi();

    Nui::ElementRenderer side();
    Nui::ElementRenderer header();
    Nui::ElementRenderer inheritableSettings();
    Nui::ElementRenderer currentSession();
    Nui::ElementRenderer sections();

    enum class Section
    {
        GeneralSettings,
        GlobalInheritables,
        Session,
        Add
    };
    struct SectionSelectorOptions
    {
        Section thisSection{Section::Session};
        std::optional<std::string> sessionId{std::nullopt};
        Nui::ElementRenderer icon{};
    };
    Nui::ElementRenderer sectionSelector(SectionSelectorOptions const& options);

    /**
     * @brief Shows a section other than a session, after keeping the edits of the session shown so far.
     */
    void activateSection(Section section);

    /**
     * @brief Shows a session in the session editor, after keeping the edits of the session shown so far.
     */
    void activateSession(std::string const& sessionId);
    bool isActive(SectionSelectorOptions const& options);

    /**
     * @brief Saves what the page shows.
     *
     * @param copiedGroup The option group a new one was just added from.
     */
    void onChange(std::optional<std::string> const& copiedGroup = std::nullopt);
    void save();

    /**
     * @brief Applies the edits of the session in the editor to the cache and writes the session into a freshly loaded
     *        state. Does nothing while the editor holds no session.
     */
    void saveLoadedSession();
    void onSaveComplete(std::optional<std::string> const& error);
    void applySettingsToState(Persistence::State& state, std::optional<std::string> const& copiedGroup);

    void loadTermiosSettingsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadSshSettingsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadSftpOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadFtpOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadProxyOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadTerminalOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadQueueOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadHistoryOptionsFromStateByKey(std::optional<std::string> const& key, Persistence::State const& state);
    void loadSessionFromState(std::string const& sessionId);

    void applyLoadedSessionToState();
    void applyReferencesToState();

    void reloadInheritables();
    void reloadInheritance();
    void deleteActiveSession();
    void renameActiveSession();
    void copyActiveSession();

    void addGroup(
        Nui::Observed<std::optional<std::string>>& currentGroupKey,
        Nui::Observed<std::vector<std::string>>& groupKeys
    );
    void removeGroup(
        Nui::Observed<std::optional<std::string>>& currentGroupKey,
        Nui::Observed<std::vector<std::string>>& groupKeys
    );
    void onChangeGroup(
        Nui::Observed<std::optional<std::string>>& currentGroupKey,
        std::optional<std::string> const& newValue,
        Nui::Observed<std::vector<std::string>>& groupKeys,
        SettingGroupParameters::InheritanceBehavior inheritanceBehavior
    );

    /**
     * @brief A settings group whose option groups this page adds, removes and switches.
     */
    Nui::ElementRenderer optionsGroup(SettingGroupParameters&& params);

    /**
     * @brief The server settings of one engine type under their header, shown while the session has that type.
     *
     * @param titleKey The language key of the header, below "settings" and "sessionOptions".
     */
    Nui::ElementRenderer engineServerSettings(
        Persistence::TerminalEngineType engineType,
        std::string const& titleKey,
        Nui::ElementRenderer content
    );

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};