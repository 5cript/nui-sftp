#pragma once

#include <frontend/settings/search/setting_factory.hpp>
#include <frontend/settings/group_keys.hpp>
#include <frontend/settings/proxy_notices.hpp>
#include <frontend/settings/ssh_options.hpp>
#include <frontend/settings/atomic_setting/bool_setting.hpp>
#include <frontend/settings/atomic_setting/combo_setting.hpp>
#include <frontend/settings/atomic_setting/number_setting.hpp>
#include <frontend/settings/atomic_setting/tag_setting.hpp>
#include <frontend/settings/atomic_setting/text_setting.hpp>

#include <persistence/state/proxy_options.hpp>
#include <persistence/state/session_options.hpp>
#include <shared_data/proxy_environment.hpp>
#include <utility/lifetime_token.hpp>

#include <functional>
#include <initializer_list>
#include <optional>
#include <string>

/**
 * @brief Edits one group of the proxy options SSH and FTP sessions share, or the overrides of one session.
 */
struct ProxyOptions : public GroupKeys
{
    /**
     * @brief The settings of the session that decide which notices apply. They outlive the proxy options.
     */
    struct Session
    {
        Nui::Observed<Persistence::TerminalEngineType>* engineType;
        SshOptions* sshOptions;
    };

  private:
    SettingFactory factory_;

  public:
    /** @brief Decides which of the others are shown. */
    ComboSetting<Persistence::ProxyMode, std::string, true> mode;
    TextSetting<true> host;
    NumberSetting<int, true> port;
    TextSetting<true> user;
    BoolSetting<true> remoteNameResolution;
    TagSetting<true> bypassHosts;

    /**
     * @param session The session whose overrides are edited, nothing for a group.
     */
    ProxyOptions(
        SettingFactory const& factory,
        std::function<void()> const& onChange,
        std::optional<Session> session = std::nullopt
    );

    void applyToState(Persistence::ProxyOptions& state) const;
    void loadFromState(Persistence::ProxyOptions const& state, bool loadRefs);
    void assumeDefaultsFrom(Persistence::ProxyOptions const& state);

    Nui::ElementRenderer render();

  private:
    /** @brief Hides a setting while the mode in effect is none of @p modes. */
    Nui::Attribute shownFor(std::initializer_list<Persistence::ProxyMode> modes);
    Nui::ElementRenderer renderNotices();
    ProxyFacts facts() const;
    /** @brief Asks the backend once for the proxies of the environment, it does not change while the app runs. */
    void requestEnvironment();

    std::optional<Session> session_;
    Nui::Observed<std::optional<SharedData::ProxyEnvironment>> environment_{factory_.eventContext()};
    bool environmentRequested_{false};
    Utility::LifetimeToken lifetime_{};
};
