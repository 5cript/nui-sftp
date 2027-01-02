#include <frontend/settings/proxy_options.hpp>

#include <frontend/settings/nullopt_reset.hpp>
#include <frontend/settings/setting_helper.hpp>
#include <frontend/test_injections.hpp>
#include <utility/language.hpp>

#include <script-nui-components/message_strip.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/val_conversion.hpp>
#include <nui/frontend/val.hpp>
#include <nui/rpc.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
    using Persistence::ProxyMode;
    using ScriptNuiComponents::StyleVariant;

    constexpr int defaultProxyPort = 1080;

    std::string modeLabel(ProxyMode mode)
    {
        switch (mode)
        {
            case ProxyMode::None:
                return language->get("settings", "proxyOptions", "modeNone");
            case ProxyMode::Environment:
                return language->get("settings", "proxyOptions", "modeEnvironment");
            case ProxyMode::Socks5:
                return "SOCKS5";
            case ProxyMode::HttpConnect:
                return "HTTP CONNECT";
        }
        return "???";
    }

    std::string protocolsLabel(ProxyProtocols protocols)
    {
        switch (protocols)
        {
            case ProxyProtocols::Ssh:
                return "SSH, SFTP";
            case ProxyProtocols::Ftp:
                return "FTP";
            case ProxyProtocols::Both:
                return "SSH, SFTP, FTP";
        }
        return "???";
    }

    std::string noticePattern(ProxyNotice::Kind kind)
    {
        using enum ProxyNotice::Kind;
        switch (kind)
        {
            case EnvironmentProxy:
                return language->get("settings", "proxyOptions", "noticeEnvironmentProxy");
            case EnvironmentUnusable:
                return language->get("settings", "proxyOptions", "noticeEnvironmentUnusable");
            case EnvironmentDirect:
                return language->get("settings", "proxyOptions", "noticeEnvironmentDirect");
            case EnvironmentEmpty:
                return language->get("settings", "proxyOptions", "noticeEnvironmentEmpty");
            case EnvironmentExceptions:
                return language->get("settings", "proxyOptions", "noticeEnvironmentExceptions");
            case JumpInsteadOfProxy:
                return language->get("settings", "proxyOptions", "noticeJumpInsteadOfProxy");
            case HostMissing:
                return language->get("settings", "proxyOptions", "noticeHostMissing");
            case JumpRefused:
                return language->get("settings", "proxyOptions", "noticeJumpRefused");
            case JumpRefusedWithExceptions:
                return language->get("settings", "proxyOptions", "noticeJumpRefusedWithExceptions");
            case CredentialsUnencrypted:
                return language->get("settings", "proxyOptions", "noticeCredentialsUnencrypted");
            case DataConnectionServer:
                return language->get("settings", "proxyOptions", "noticeDataConnectionServer");
        }
        return "???";
    }

    /** @brief The text of @p notice: its pattern takes the protocols first, then the arguments. */
    std::string noticeText(ProxyNotice const& notice)
    {
        std::vector<std::string> arguments{protocolsLabel(notice.protocols)};
        if (notice.kind == ProxyNotice::Kind::EnvironmentUnusable)
        {
            for (auto const& problem : notice.arguments)
                arguments.push_back(language->translate(problem));
        }
        else
            arguments.insert(arguments.end(), notice.arguments.begin(), notice.arguments.end());
        return formatWithArguments(noticePattern(notice.kind), arguments);
    }

    StyleVariant noticeStyle(ProxyNotice::Kind kind)
    {
        using enum ProxyNotice::Kind;
        switch (kind)
        {
            case EnvironmentUnusable:
            case HostMissing:
            case JumpRefused:
            case JumpRefusedWithExceptions:
                return StyleVariant::Danger;
            case JumpInsteadOfProxy:
            case CredentialsUnencrypted:
                return StyleVariant::Warning;
            case EnvironmentProxy:
            case EnvironmentDirect:
            case EnvironmentEmpty:
            case EnvironmentExceptions:
            case DataConnectionServer:
                return StyleVariant::Primary;
        }
        return StyleVariant::Primary;
    }

    Nui::ElementRenderer noticeStrip(ProxyNotice const& notice)
    {
        const auto variant = noticeStyle(notice.kind);
        return ScriptNuiComponents::messageStrip({
            .text = noticeText(notice),
            .styleVariant = variant,
            .attributes = {TEST_ID("proxy-notice") TEST_ATTRIBUTE("style", ScriptNuiComponents::toString(variant))},
        });
    }
}

ProxyOptions::ProxyOptions(
    SettingFactory const& factory,
    std::function<void()> const& onChange,
    std::optional<Session> session
)
    : GroupKeys{factory.eventContext()}
    , factory_{factory.forGroup(groupKey)}
    , mode{
          {ProxyMode::None, ProxyMode::Environment, ProxyMode::Socks5, ProxyMode::HttpConnect},
          factory_.identity({"proxyOptions", "mode"}),
          onChange,
          nulloptReset(mode, onChange),
          modeLabel
      }
    , host{
          factory_.identity({"proxyOptions", "host"}),
          onChange,
          nulloptReset(host, onChange)
      }
    , port{
          factory_.identity({"proxyOptions", "port"}),
          onChange,
          nulloptReset(port, onChange),
          {
              .minValue = 1,
              .maxValue = 65535,
          }
      }
    , user{
          factory_.identity({"proxyOptions", "user"}),
          onChange,
          nulloptReset(user, onChange)
      }
    , remoteNameResolution{
          factory_.identity({"proxyOptions", "remoteNameResolution"}),
          onChange,
          nulloptReset(remoteNameResolution, onChange)
      }
    , bypassHosts{
          factory_.identity({"proxyOptions", "bypassHosts"}),
          onChange,
          nulloptReset(bypassHosts, onChange),
          []()
          {
              return language->get("settings", "proxyOptions", "bypassHostsPlaceholder");
          }
      }
    , session_{session}
{
    mode.fallback(Persistence::defaultProxyMode);
    port.fallback(defaultProxyPort);
    remoteNameResolution.fallback(true);
}

void ProxyOptions::applyToState(Persistence::ProxyOptions& state) const
{
    assignIfValid(state.mode, mode);
    assignIfValid(state.host, host);
    assignIfValid(state.port, port);
    assignIfValid(state.user, user);
    assignIfValid(state.remoteNameResolution, remoteNameResolution);
    assignIfValid(state.bypassHosts, bypassHosts);
}

void ProxyOptions::loadFromState(Persistence::ProxyOptions const& state, bool)
{
    mode.value(state.mode);
    host.value(state.host);
    port.value(state.port);
    user.value(state.user);
    remoteNameResolution.value(state.remoteNameResolution);
    bypassHosts.value(state.bypassHosts);
    requestEnvironment();
}

void ProxyOptions::assumeDefaultsFrom(Persistence::ProxyOptions const& state)
{
    mode.inherit(state.mode);
    host.inherit(state.host);
    port.inherit(state.port);
    user.inherit(state.user);
    remoteNameResolution.inherit(state.remoteNameResolution);
    bypassHosts.inherit(state.bypassHosts);
}

Nui::ElementRenderer ProxyOptions::render()
{
    using Nui::Elements::fragment;

    return fragment(
        mode(),
        renderNotices(),
        host({shownFor({ProxyMode::Socks5, ProxyMode::HttpConnect})}),
        port({shownFor({ProxyMode::Socks5, ProxyMode::HttpConnect})}),
        user({shownFor({ProxyMode::Socks5, ProxyMode::HttpConnect})}),
        remoteNameResolution({shownFor({ProxyMode::Socks5})}),
        bypassHosts({shownFor({ProxyMode::Socks5, ProxyMode::HttpConnect})})
    );
}

Nui::Attribute ProxyOptions::shownFor(std::initializer_list<ProxyMode> modes)
{
    using namespace Nui::Attributes;

    return style =
               observe(mode.effectiveValue())
                   .generate(
                       [modes = std::vector<ProxyMode>{modes}](std::optional<ProxyMode> const& current) -> std::string
                       {
                           const auto inEffect = current.value_or(Persistence::defaultProxyMode);
                           const bool shown = std::ranges::find(modes, inEffect) != modes.end();
                           return shown ? "" : "display: none;";
                       }
                   );
}

Nui::ElementRenderer ProxyOptions::renderNotices()
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // clang-format off
    const auto strips = [this]() -> Nui::ElementRenderer
    {
        auto notices = proxyNotices(facts());
        if (notices.empty())
            return Nui::nil();
        return div{class_ = "settings-notice-list"}(
            Nui::range(std::move(notices)),
            [](long long, ProxyNotice const& notice) -> Nui::ElementRenderer
            {
                return noticeStrip(notice);
            }
        );
    };

    if (!session_)
    {
        return div{class_ = "settings-notice"}(
            observe(
                mode.effectiveValue(),
                host.effectiveValue(),
                user.effectiveValue(),
                remoteNameResolution.effectiveValue(),
                bypassHosts.effectiveValue(),
                environment_,
                language->observedLanguage()
            ),
            strips
        );
    }
    return div{class_ = "settings-notice"}(
        observe(
            mode.effectiveValue(),
            host.effectiveValue(),
            user.effectiveValue(),
            remoteNameResolution.effectiveValue(),
            bypassHosts.effectiveValue(),
            environment_,
            language->observedLanguage(),
            *session_->engineType,
            session_->sshOptions->proxyJump.effectiveValue(),
            session_->sshOptions->proxyCommand.effectiveValue()
        ),
        strips
    );
    // clang-format on
}

ProxyFacts ProxyOptions::facts() const
{
    ProxyFacts facts{
        .mode = mode.effectiveValue()->value_or(Persistence::defaultProxyMode),
        .environment = environment_.value(),
        .hasHost = !host.effectiveValue()->value_or("").empty(),
        .hasUser = !user.effectiveValue()->value_or("").empty(),
        .hasBypassHosts = !bypassHosts.effectiveValue()->value_or(std::vector<std::string>{}).empty(),
        .remoteNameResolution = remoteNameResolution.effectiveValue()->value_or(true),
    };
    if (!session_)
        return facts;
    if (session_->engineType->value() == Persistence::TerminalEngineType::ftp)
    {
        facts.protocols = ProxyProtocols::Ftp;
        return facts;
    }
    facts.protocols = ProxyProtocols::Ssh;
    facts.hasJump = jumpCounts(
        Paths::defaultLocalPlatform(),
        session_->sshOptions->proxyJump.effectiveValue().value(),
        session_->sshOptions->proxyCommand.effectiveValue().value()
    );
    return facts;
}

void ProxyOptions::requestEnvironment()
{
    if (environmentRequested_)
        return;
    environmentRequested_ = true;
    Nui::RpcClient::callWithBackChannel(
        "Proxy::environment",
        lifetime_.guarded(
            [this](Nui::val reply)
            {
                SharedData::ProxyEnvironment environment{};
                Nui::convertFromVal(reply, environment);
                environment_ = std::move(environment);
                updateSettingsPage(factory_.eventContext());
            }
        )
    );
}
