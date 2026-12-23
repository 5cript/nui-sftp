#include <frontend/settings/proxy_notices.hpp>

#include <utility/algorithm/case_convert.hpp>

namespace
{
    using Kind = ProxyNotice::Kind;

    ProxyNotice noticeOf(std::optional<SharedData::ProxyVariable> const& variable, ProxyProtocols protocols)
    {
        if (!variable)
            return {.kind = Kind::EnvironmentDirect, .protocols = protocols};
        if (variable->problem)
            return {.kind = Kind::EnvironmentUnusable, .protocols = protocols, .arguments = {*variable->problem}};
        return {.kind = Kind::EnvironmentProxy, .protocols = protocols, .arguments = {variable->url, variable->name}};
    }

    std::vector<ProxyNotice> environmentNotices(ProxyFacts const& facts)
    {
        if (!facts.environment)
            return {};
        auto const& [ssh, ftp, noProxy] = *facts.environment;
        const bool showsSsh = facts.protocols != ProxyProtocols::Ftp;
        const bool showsFtp = facts.protocols != ProxyProtocols::Ssh;
        const bool sshHasProxy = showsSsh && ssh;
        const bool ftpHasProxy = showsFtp && ftp;
        if (!sshHasProxy && !ftpHasProxy)
            return {{.kind = Kind::EnvironmentEmpty, .protocols = facts.protocols}};

        std::vector<ProxyNotice> notices{};
        if (sshHasProxy && ftpHasProxy && ssh->name == ftp->name)
            notices.push_back(noticeOf(ssh, ProxyProtocols::Both));
        else
        {
            if (showsSsh)
                notices.push_back(noticeOf(ssh, ProxyProtocols::Ssh));
            if (showsFtp)
                notices.push_back(noticeOf(ftp, ProxyProtocols::Ftp));
        }
        if (noProxy)
            notices.push_back(
                {.kind = Kind::EnvironmentExceptions, .protocols = facts.protocols, .arguments = {*noProxy}}
            );
        if (sshHasProxy && facts.hasJump)
            notices.push_back({.kind = Kind::JumpInsteadOfProxy, .protocols = ProxyProtocols::Ssh});
        return notices;
    }

    std::vector<ProxyNotice> manualNotices(ProxyFacts const& facts)
    {
        std::vector<ProxyNotice> notices{};
        if (facts.hasJump && facts.protocols != ProxyProtocols::Ftp)
            notices.push_back({.kind = Kind::JumpRefused, .protocols = ProxyProtocols::Ssh});
        if (facts.hasUser)
            notices.push_back({.kind = Kind::CredentialsUnencrypted, .protocols = facts.protocols});
        if (facts.mode == Persistence::ProxyMode::Socks5 && facts.remoteNameResolution &&
            facts.protocols != ProxyProtocols::Ssh)
            notices.push_back({.kind = Kind::DataConnectionServer, .protocols = ProxyProtocols::Ftp});
        return notices;
    }
}

std::vector<ProxyNotice> proxyNotices(ProxyFacts const& facts)
{
    switch (facts.mode)
    {
        case Persistence::ProxyMode::None:
            return {};
        case Persistence::ProxyMode::Environment:
            return environmentNotices(facts);
        case Persistence::ProxyMode::Socks5:
        case Persistence::ProxyMode::HttpConnect:
            return manualNotices(facts);
    }
    return {};
}

bool isJumpSet(std::optional<std::string> const& option)
{
    return option && !option->empty() && Utility::Algorithm::caseInsensitiveCompare(*option, "none") != 0;
}
