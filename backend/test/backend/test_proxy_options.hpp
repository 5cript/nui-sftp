#pragma once

#include "test_environment.hpp"

#include <persistence/state/state.hpp>
#include <persistence/state_holder.hpp>
#include <persistence/unknown_enum_values.hpp>
#include <constants/persistence.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>
#include <nui/backend/filesystem/special_paths.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    namespace ProxyOptionsSupport
    {
        inline nlohmann::json sshServerUsing(std::string const& proxyGroup)
        {
            return nlohmann::json{
                {"type", "ssh"},
                {"engine", {{"host", "ssh.example.com"}, {"proxyOptions", {{"$ref", proxyGroup}}}}},
            };
        }

        inline nlohmann::json ftpServerUsing(std::string const& proxyGroup)
        {
            return nlohmann::json{
                {"type", "ftp"},
                {"engine", {{"host", "ftp.example.com"}, {"proxyOptions", {{"$ref", proxyGroup}}}}},
            };
        }

        inline nlohmann::json officeProxy()
        {
            return nlohmann::json{
                {"mode", "Socks5"},
                {"host", "proxy.office"},
                {"port", 1081},
                {"user", "me"},
                {"remoteNameResolution", false},
                {"bypassHosts", {".internal", "10.0.0.0/8"}},
            };
        }

        inline Persistence::SshSessionOptions const& sshOf(Persistence::SessionOptions const& session)
        {
            return std::get<Persistence::SshSessionOptions>(session.engine);
        }

        inline Persistence::FtpSessionOptions const& ftpOf(Persistence::SessionOptions const& session)
        {
            return std::get<Persistence::FtpSessionOptions>(session.engine);
        }

        inline bool namesProxyOptions(std::vector<std::string> const& members)
        {
            return std::ranges::any_of(
                members,
                [](std::string const& member)
                {
                    return member.find("proxyOptions") != std::string::npos;
                }
            );
        }

        /** @brief Removes every "proxyOptions" member, as a config of a version before proxies has none. */
        inline void removeProxyOptions(nlohmann::json& json)
        {
            if (json.is_object())
            {
                json.erase("proxyOptions");
                for (auto& [key, value] : json.items())
                    removeProxyOptions(value);
            }
            else if (json.is_array())
            {
                for (auto& value : json)
                    removeProxyOptions(value);
            }
        }
    }

    using namespace ProxyOptionsSupport;

    TEST(ProxyOptionsTests, GroupsAndReferencesAreReadAndWrittenBack)
    {
        const auto before = nlohmann::json{
            {"proxyOptions", {{"default", {{"mode", "Environment"}}}, {"office", officeProxy()}}},
            {"sessions", {{"server", sshServerUsing("office")}, {"files", ftpServerUsing("default")}}},
            {"lastDirectConnectInheritables", {{"proxyOptions", "office"}}},
        };

        const auto state = before.get<Persistence::State>();

        auto const& office = state.proxyOptions.at("office");
        EXPECT_EQ(office.mode, Persistence::ProxyMode::Socks5);
        EXPECT_EQ(office.host, "proxy.office");
        EXPECT_EQ(office.port, 1081);
        EXPECT_EQ(office.user, "me");
        EXPECT_EQ(office.remoteNameResolution, false);
        EXPECT_EQ(office.bypassHosts, (std::vector<std::string>{".internal", "10.0.0.0/8"}));
        EXPECT_EQ(state.proxyOptions.at("default").mode, Persistence::ProxyMode::Environment);
        EXPECT_EQ(sshOf(state.sessions.at("server")).proxyOptions.ref(), "office");
        EXPECT_EQ(ftpOf(state.sessions.at("files")).proxyOptions.ref(), "default");
        ASSERT_TRUE(state.lastDirectConnectInheritables);
        EXPECT_EQ(state.lastDirectConnectInheritables->proxyOptions, "office");

        const auto written = nlohmann::json(state);
        EXPECT_EQ(written["proxyOptions"], before["proxyOptions"]);
        EXPECT_EQ(written["sessions"]["server"]["engine"]["proxyOptions"], (nlohmann::json{{"$ref", "office"}}));
        EXPECT_EQ(written["sessions"]["files"]["engine"]["proxyOptions"], (nlohmann::json{{"$ref", "default"}}));
        EXPECT_EQ(written["lastDirectConnectInheritables"]["proxyOptions"], "office");
    }

    TEST(ProxyOptionsTests, SessionsOfAnEarlierVersionReferenceTheDefaultGroupSilently)
    {
        auto before = nlohmann::json{
            {"sessions", {{"server", sshServerUsing("default")}, {"files", ftpServerUsing("default")}}},
            {"lastDirectConnect", {{"host", "direct.example.com"}}},
            {"lastDirectConnectInheritables", {{"sshOptions", "default"}}},
        };
        removeProxyOptions(before);

        auto state = before.get<Persistence::State>();

        auto const& ssh = sshOf(state.sessions.at("server"));
        auto const& ftp = ftpOf(state.sessions.at("files"));
        ASSERT_TRUE(ssh.proxyOptions.hasReference());
        ASSERT_TRUE(ftp.proxyOptions.hasReference());
        EXPECT_EQ(ssh.proxyOptions.ref(), "default");
        EXPECT_EQ(ftp.proxyOptions.ref(), "default");
        EXPECT_FALSE(namesProxyOptions(ssh.defaultedMissingMembers()));
        EXPECT_FALSE(namesProxyOptions(ftp.defaultedMissingMembers()));
        ASSERT_TRUE(state.lastDirectConnect);
        ASSERT_TRUE(state.lastDirectConnect->proxyOptions.hasReference());
        EXPECT_EQ(state.lastDirectConnect->proxyOptions.ref(), "default");
        ASSERT_TRUE(state.lastDirectConnectInheritables);
        EXPECT_EQ(state.lastDirectConnectInheritables->proxyOptions, "default");
        EXPECT_FALSE(namesProxyOptions(state.lastDirectConnectInheritables->defaultedMissingMembers()));
        EXPECT_FALSE(namesProxyOptions(state.collectMissingMembers(state)));
    }

    TEST(ProxyOptionsTests, NewSessionsReferenceTheDefaultGroup)
    {
        const auto ssh = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ssh);
        const auto ftp = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ftp);

        EXPECT_EQ(sshOf(ssh).proxyOptions.ref(), "default");
        EXPECT_EQ(ftpOf(ftp).proxyOptions.ref(), "default");
    }

    TEST(ProxyOptionsTests, InheritablesPointBothSessionTypesAtTheirProxyGroup)
    {
        auto ssh = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ssh);
        auto ftp = Persistence::SessionOptions::create(std::nullopt, Persistence::TerminalEngineType::ftp);
        const Persistence::InheritableReferences references{.proxyOptions = "office"};

        references.applyTo(ssh);
        references.applyTo(ftp);

        EXPECT_EQ(sshOf(ssh).proxyOptions.ref(), "office");
        EXPECT_EQ(ftpOf(ftp).proxyOptions.ref(), "office");
    }

    TEST(ProxyOptionsTests, NoProxyInASessionWinsOverASocks5Group)
    {
        const auto state =
            nlohmann::json{
                {"proxyOptions", {{"office", officeProxy()}}},
                {"sessions", {{"server", sshServerUsing("office")}}},
            }
                .get<Persistence::State>();
        auto session = state.sessions.at("server");
        std::get<Persistence::SshSessionOptions>(session.engine).proxyOptions.value().mode =
            Persistence::ProxyMode::None;

        state.resolveReferencesOf(session);

        auto const& resolved = sshOf(session).proxyOptions.value();
        EXPECT_EQ(resolved.mode, Persistence::ProxyMode::None);
        EXPECT_EQ(resolved.host, "proxy.office");
    }

    TEST(ProxyOptionsTests, ASocks5SessionWinsOverAGroupWithoutProxy)
    {
        const auto state =
            nlohmann::json{
                {"proxyOptions", {{"direct", {{"mode", "None"}, {"user", "group-user"}}}}},
                {"sessions", {{"files", ftpServerUsing("direct")}}},
            }
                .get<Persistence::State>();
        auto session = state.sessions.at("files");
        auto& own = std::get<Persistence::FtpSessionOptions>(session.engine).proxyOptions.value();
        own.mode = Persistence::ProxyMode::Socks5;
        own.host = "proxy.session";

        state.resolveReferencesOf(session);

        auto const& resolved = ftpOf(session).proxyOptions.value();
        EXPECT_EQ(resolved.mode, Persistence::ProxyMode::Socks5);
        EXPECT_EQ(resolved.host, "proxy.session");
        EXPECT_EQ(resolved.user, "group-user");
    }

    TEST(ProxyOptionsTests, AnUnsetModeStaysUnsetThroughAGroupWithout)
    {
        const auto state =
            nlohmann::json{
                {"proxyOptions", {{"default", nlohmann::json::object()}}},
                {"sessions", {{"server", sshServerUsing("default")}}},
            }
                .get<Persistence::State>();
        auto session = state.sessions.at("server");

        state.resolveReferencesOf(session);

        EXPECT_FALSE(sshOf(session).proxyOptions.value().mode.has_value());
    }

    TEST(ProxyOptionsTests, ASessionWhoseGroupWasDeletedTakesTheDefaultGroup)
    {
        const auto state =
            nlohmann::json{
                {"proxyOptions", {{"default", officeProxy()}}},
                {"sessions", {{"server", sshServerUsing("deleted")}}},
            }
                .get<Persistence::State>();
        auto session = state.sessions.at("server");

        state.resolveReferencesOf(session);

        auto const& resolved = sshOf(session).proxyOptions.value();
        EXPECT_EQ(resolved.mode, Persistence::ProxyMode::Socks5);
        EXPECT_EQ(resolved.host, "proxy.office");
    }

    TEST(ProxyOptionsTests, SessionOverridesAreReadAndWrittenBack)
    {
        auto session = sshServerUsing("office");
        session["engine"]["proxyOptions"] = {{"$ref", "office"}, {"mode", "None"}, {"port", 1090}};
        const auto before = nlohmann::json{
            {"proxyOptions", {{"office", officeProxy()}}},
            {"sessions", {{"server", session}}},
        };

        const auto state = before.get<Persistence::State>();

        auto const& own = sshOf(state.sessions.at("server")).proxyOptions;
        ASSERT_TRUE(own.hasReference());
        EXPECT_EQ(own.ref(), "office");
        EXPECT_EQ(own.value().mode, Persistence::ProxyMode::None);
        EXPECT_EQ(own.value().port, 1090);
        EXPECT_FALSE(own.value().host.has_value());
        EXPECT_EQ(
            nlohmann::json(state)["sessions"]["server"]["engine"]["proxyOptions"], session["engine"]["proxyOptions"]
        );
    }

    TEST(ProxyOptionsTests, AnUnknownModeInASessionIsReportedAndTheGroupModeApplies)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["proxyOptions"]["office"] = officeProxy();
        before["sessions"]["server"] = sshServerUsing("office");
        before["sessions"]["server"]["engine"]["proxyOptions"]["mode"] = "Socks4";

        const auto state = before.get<Persistence::State>();

        const auto unknown = Persistence::collectUnknownEnumValues(state);
        ASSERT_EQ(unknown.size(), 1u);
        EXPECT_EQ(Persistence::jsonPointerOf(unknown.front()).to_string(), "/sessions/server/engine/proxyOptions/mode");
        auto session = state.sessions.at("server");
        state.resolveReferencesOf(session);
        EXPECT_EQ(sshOf(session).proxyOptions.value().mode, Persistence::ProxyMode::Socks5);
    }

    TEST(ProxyOptionsTests, AnUnknownModeIsEmptiedAndReported)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["proxyOptions"]["office"] = officeProxy();
        before["proxyOptions"]["office"]["mode"] = "Socks4";

        const auto state = before.get<Persistence::State>();

        auto const& office = state.proxyOptions.at("office");
        EXPECT_FALSE(office.mode.has_value());
        EXPECT_EQ(office.host, "proxy.office");
        const auto unknown = Persistence::collectUnknownEnumValues(state);
        ASSERT_EQ(unknown.size(), 1u);
        EXPECT_EQ(Persistence::jsonPointerOf(unknown.front()).to_string(), "/proxyOptions/office/mode");
        EXPECT_EQ(unknown.front().value, R"("Socks4")");
    }

#ifndef _WIN32
    TEST(ProxyOptionsTests, StateHolderAddsTheDefaultGroupToAConfigOfAnEarlierVersionWithoutWarnings)
    {
        const ScopedVariable configHomeVariable{"XDG_CONFIG_HOME", (temporaryRoot / "proxy_options_earlier").string()};
        const auto path = Nui::resolvePath(Constants::persistencePath);
        std::filesystem::create_directories(path.parent_path());
        const auto write = [&path](nlohmann::json const& config)
        {
            std::ofstream writer{path, std::ios_base::binary};
            writer << config.dump(4);
        };
        const auto read = [&path]()
        {
            std::ifstream reader{path, std::ios_base::binary};
            return nlohmann::json::parse(reader);
        };
        const auto load = [](Persistence::StateHolder& holder)
        {
            std::optional<std::string> loadError{"not loaded"};
            Persistence::LoadWarnings warnings{};
            holder.load(
                [&loadError, &warnings](
                    std::optional<std::string> const& error,
                    Persistence::StateHolder&,
                    Persistence::LoadWarnings const& loaded
                )
                {
                    loadError = error;
                    warnings = loaded;
                }
            );
            EXPECT_FALSE(loadError.has_value()) << *loadError;
            return warnings;
        };

        // A first load completes the config as this version writes it; without its proxy members it is one of an
        // earlier version.
        write(
            nlohmann::json{
                {"sessions", {{"server", sshServerUsing("default")}, {"files", ftpServerUsing("default")}}},
                {"lastDirectConnect", {{"host", "direct.example.com"}}},
                {"lastDirectConnectInheritables", nlohmann::json::object()},
            }
        );
        {
            Persistence::StateHolder completing{};
            load(completing);
        }
        auto earlier = read();
        removeProxyOptions(earlier);
        write(earlier);

        Persistence::StateHolder holder{};
        const auto warnings = load(holder);

        for (auto const& warning : warnings)
            ADD_FAILURE() << "Warning " << static_cast<int>(warning.kind) << ": " << nlohmann::json(warning.arguments);
        ASSERT_TRUE(holder.stateCache().proxyOptions.contains("default"));
        EXPECT_EQ(holder.stateCache().proxyOptions.at("default").mode, Persistence::ProxyMode::Environment);
        auto const& server = sshOf(holder.stateCache().sessions.at("server"));
        ASSERT_TRUE(server.proxyOptions.hasReference());
        EXPECT_EQ(server.proxyOptions.ref(), "default");
        const auto written = read();
        EXPECT_EQ(written["proxyOptions"]["default"], (nlohmann::json{{"mode", "Environment"}}));
        EXPECT_EQ(written["sessions"]["files"]["engine"]["proxyOptions"], (nlohmann::json{{"$ref", "default"}}));
    }
#endif
}
